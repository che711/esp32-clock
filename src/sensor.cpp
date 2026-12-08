#include "sensor.h"
#include "config.h"
#include "aht20_calc.h"
#include <Wire.h>
#include <Adafruit_BMP280.h>

// ============================================================
//  sensor.cpp — модуль AHT20 + BMP280 на одной шине I²C.
//
//  AHT20: температура и влажность. BMP280: давление (его температура нужна
//  как t_fine для компенсации давления и как запасная, см. finishRead).
//  Отказы независимы: молчащий AHT20 не гасит давление, молчащий BMP280 —
//  температуру и влажность. Без давления нет ни QNH, ни тренда, ни прогноза,
//  и только это valid и говорит; температура живёт по своему tempValid.
//
//  Замер — в два шага (sensorStart / sensorPoll), см. Aht20Measure.
// ============================================================

static Adafruit_BMP280 bmp;
static bool bmpInitialized = false;
static bool ahtInitialized = false;

// Датчик отвечает ~80 мс после команды замера (даташит). Ждём их уже не
// delay() на месте, а между оборотами loop() (Aht20Measure в aht20_calc.h).
#define AHT20_MEASURE_MS   80
#define AHT20_BUSY_RETRY   4     // повторных чтений, если датчик ещё занят
#define AHT20_BUSY_GAP_MS  10UL  // через сколько читать повторно

static Aht20Measure ahtMeas;
static bool         readPending = false;   // замер начат, результат не отдан

// Кольцевой буфер для тренда давления (логика — в weather_calc.h)
static PressureHistory history;

// Поиск датчика и настройка. Молча: говорить, нашёлся ли он, — дело
// вызывающих, у первого старта и у повторной попытки слова разные.
static bool bmpBegin() {
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);   // повторный вызов безвреден
#if BMP280_I2C_ADDR
    if (!bmp.begin(BMP280_I2C_ADDR)) return false;
#else
    // Адрес зависит от того, куда на модуле посажен SDO, и в описании лота его
    // нет, поэтому пробуем оба.
    if (!bmp.begin(0x77) && !bmp.begin(0x76)) return false;
#endif

    // Профиль «weather monitoring» из даташита Bosch: forced, ×1/×1, без
    // фильтра. Раньше стояли ×2/×16 и IIR ×4. Фильтр в forced-режиме хранит
    // состояние между замерами, а замеры тут раз в одну-две минуты, — так
    // что он сглаживал не шум, а саму погоду: ступенька давления доходила
    // до показаний за несколько замеров, то есть за минуты. Оверсэмплинг ×16
    // давит шум, который на минутном шаге и так ниже порога тренда
    // (±0.5 гПа/ч против ~0.03 гПа шума на ×1). Standby в forced не
    // используется, стоит для полноты вызова.
    bmp.setSampling(
        Adafruit_BMP280::MODE_FORCED,
        Adafruit_BMP280::SAMPLING_X1,
        Adafruit_BMP280::SAMPLING_X1,
        Adafruit_BMP280::FILTER_OFF,
        Adafruit_BMP280::STANDBY_MS_1
    );
    return true;
}


// ─── AHT20 ───────────────────────────────────────────────────
static bool ahtWrite(const uint8_t* buf, size_t n) {
    Wire.beginTransmission(AHT20_I2C_ADDR);
    Wire.write(buf, n);
    return Wire.endTransmission() == 0;
}

static bool ahtRead(uint8_t* buf, uint8_t n) {
    if (Wire.requestFrom((uint8_t)AHT20_I2C_ADDR, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}

// Поиск датчика и запуск. Молча — по той же причине, что и bmpBegin().
// Даташит просит 40 мс после подачи питания до первой команды; к вызову из
// setup() прошла уже секунда с лишним (delay(1500) в начале).
static bool ahtBegin() {
    Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    uint8_t status;
    if (!ahtRead(&status, 1)) return false;
    if (!(status & AHT20_STATUS_CALIBRATED)) {
        const uint8_t init[3] = {0xBE, 0x08, 0x00};
        if (!ahtWrite(init, sizeof(init))) return false;
        delay(10);
    }
    return true;
}

// Шаг первый: команда замера. false — датчик не ответил.
static bool ahtTrigger() {
    const uint8_t trigger[3] = {0xAC, 0x33, 0x00};
    if (!ahtWrite(trigger, sizeof(trigger))) {
        Serial.println("[AHT20] Нет ответа на команду замера!");
        return false;
    }
    ahtMeas.begin(millis(), AHT20_MEASURE_MS, AHT20_BUSY_RETRY);
    return true;
}

// Что вышло из попытки прочитать ответ.
enum class AhtPoll : uint8_t { Wait, Ok, Failed };

// Шаг второй: чтение и разбор, если подошло время. Причина отказа — в Serial.
static AhtPoll ahtCollect(Aht20Reading& out) {
    const uint32_t now = millis();
    if (!ahtMeas.readDue(now)) return AhtPoll::Wait;

    uint8_t frame[AHT20_FRAME_LEN];
    if (!ahtRead(frame, sizeof(frame))) {
        ahtMeas.finish();
        Serial.println("[AHT20] Ответ не прочитан!");
        return AhtPoll::Failed;
    }
    const Aht20Result r = aht20Decode(frame, out);
    if (r == Aht20Result::Ok) { ahtMeas.finish(); return AhtPoll::Ok; }
    if (r == Aht20Result::Busy) {
        if (ahtMeas.onBusy(now, AHT20_BUSY_GAP_MS)) return AhtPoll::Wait;
        Serial.println("[AHT20] Замер не завершился!");
        return AhtPoll::Failed;
    }
    ahtMeas.finish();
    Serial.printf("[AHT20] Плохой ответ (код %u)\n", (unsigned)r);
    return AhtPoll::Failed;
}

bool sensorInit() {
    bmpInitialized = bmpBegin();
    ahtInitialized = ahtBegin();

    if (bmpInitialized) Serial.println("[BMP280] Инициализация успешна.");
    else                Serial.println("[BMP280] Устройство не найдено!");
    if (ahtInitialized) Serial.println("[AHT20] Инициализация успешна.");
    else                Serial.printf("[AHT20] Устройство не найдено (адрес 0x%02X)!\n",
                                      AHT20_I2C_ADDR);

    // Тревожный сигнал на старте — только если нет давления: без него
    // показания невалидны. Молчащий AHT20 не мешает работе (температуру тогда
    // даёт BMP280), а из логов и с дашборда это видно.
    return bmpInitialized;
}

// Второй половине замера AHT20 уже не нужен: всё, что от него осталось, —
// числа. BMP280 читается здесь же, а не в sensorStart(): его forced-замер на
// ×1/×1 укладывается в единицы миллисекунд, и делить его на шаги незачем.
static SensorData finishRead(float ahtT, float ahtH, float tempOffsetC) {
    SensorData data{};

    // ── AHT20: температура и влажность ───────────────────────
    // Кладём сразу, до BMP280: его отказ ниже возвращает data раньше времени,
    // а температура и влажность должны в нём уцелеть. Раньше уцелевала только
    // влажность — valid был один на всё, и с умершим барометром экран писал
    // «--» и «no sensor», MQTT молчал, а в истории была дыра при живом AHT20.
    const bool haveAht = !isnan(ahtT);
    if (haveAht) {
        data.temperature   = ahtT + tempOffsetC;
        data.tempValid     = true;
        // Влажность — к той же температуре, что и показание (поправка на
        // панель входит и туда): см. humidityAtTemp.
        data.humidity      = humidityAtTemp(ahtH, ahtT, data.temperature);
        data.humidityValid = true;
    }

    // ── BMP280: давление ─────────────────────────────────────
    // Датчика нет — ищем его заново на каждом плановом замере. Раньше
    // bmpInitialized ставился один раз в setup(), и датчик, не ответивший на
    // старте (контакт, питание модуля поднялось позже) или отвалившийся на
    // ходу, пропадал до перезагрузки: «no sensor» на экране при исправном
    // BMP280. Попытка стоит одну транзакцию I²C раз в минуту-две, а дашборд
    // возврат уже умеет показать («BMP280 sensor online»).
    if (!bmpInitialized) {
        bmpInitialized = bmpBegin();
        if (!bmpInitialized) return data;
        Serial.println("[BMP280] Датчик снова на связи.");
    }

    // Сбой замера — повод начать с поиска: датчик, переживший провал питания,
    // встаёт со сброшенными регистрами, и bmp.begin() заново читает и его
    // калибровку. Следующий плановый замер так и сделает.
    if (!bmp.takeForcedMeasurement()) {
        bmpInitialized = false;
        Serial.println("[BMP280] Измерение не завершилось!");
        return data;
    }

    // Температуру BMP280 читаем всегда, даже когда берём температуру с AHT20:
    // readPressure() компенсирует давление по t_fine, который библиотека
    // обновляет именно в readTemperature(). Без этого вызова давление
    // считалось бы по t_fine прошлого замера.
    const float tBmp = bmp.readTemperature();
    float p = bmp.readPressure() / 100.0f;

    // Температуру воздуха даёт AHT20 (±0.3 °C против ±1.0 у BMP280); BMP280 —
    // запасной источник. Поправку вносим до QNH и плотности: они считаются от
    // температуры воздуха, а не подогретого корпуса. Давление она не трогает —
    // компенсацию библиотека ведёт от t_fine, температуры самого кристалла,
    // по которой датчик калибровали на заводе.
    const float t = haveAht ? data.temperature : tBmp + tempOffsetC;

    // Мусор вместо чисел — тот же случай: отвалившийся датчик отвечает
    // единицами на шине, и из них выходит давление вне всякого диапазона.
    // Температура AHT20 при этом остаётся: она пришла с другого чипа.
    if (!weatherPlausible(t, p)) {
        bmpInitialized = false;
        Serial.println("[BMP280] Некорректные данные!");
        return data;
    }

    data.temperature = t;
    data.tempValid   = true;
    data.pressure    = p;
    data.valid       = true;

    // ── Производные (формулы — в weather_calc.h) ─────────────
    data.pressureMmHg = pressureToMmHg(p);
    data.pressureQnh  = pressureToQnh(p, t, HOME_ALTITUDE_M);
    data.airDensity   = airDensityOf(p, t);

    history.maybePush(p, millis(),
                      PRESSURE_HISTORY_INTERVAL_MS - PRESSURE_HISTORY_SLACK_MS);
    data.pressureTrend = history.trendPerHour();
    data.forecastIcon  = forecastFromTrend(data.pressureTrend, history.count);

    return data;
}

void sensorStart() {
    // Тот же порядок действий, что у BMP280: нет датчика — ищем заново на
    // каждом плановом замере, сбой замера — повод начать с поиска.
    if (!ahtInitialized) {
        ahtInitialized = ahtBegin();
        if (ahtInitialized) Serial.println("[AHT20] Датчик на связи.");
    }
    ahtMeas.finish();   // недочитанный прошлый замер не продолжаем
    if (ahtInitialized && !ahtTrigger()) ahtInitialized = false;
    readPending = true;
}

bool sensorPoll(float tempOffsetC, SensorData* out) {
    if (!readPending) return false;

    float ahtT = NAN, ahtH = NAN;
    if (ahtMeas.active) {
        Aht20Reading r;
        switch (ahtCollect(r)) {
        case AhtPoll::Wait:   return false;
        case AhtPoll::Ok:     ahtT = r.tempC; ahtH = r.humidityPct; break;
        case AhtPoll::Failed: ahtInitialized = false; break;
        }
    }

    readPending = false;
    *out = finishRead(ahtT, ahtH, tempOffsetC);
    return true;
}

uint32_t sensorWaitMs() {
    return readPending ? ahtMeas.msLeft(millis()) : 0;
}

bool sensorPending() { return readPending; }

SensorData sensorRead(float tempOffsetC) {
    // Ждём на месте: зовут из setup(), где цикла, на который можно было бы
    // отложить чтение, ещё нет. Срок ограничен — 80 мс и четыре повтора по 10.
    SensorData data{};
    sensorStart();
    while (!sensorPoll(tempOffsetC, &data)) {
        uint32_t w = sensorWaitMs();
        delay(w ? w : 1);
    }
    return data;
}
