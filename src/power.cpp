#include "power.h"
#include "config.h"
#include "app.h"
#include "display.h"
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_pm.h>
#include <driver/gpio.h>

// ============================================================
//  power.cpp — состояние уровня и его применение к железу.
// ============================================================

// Выбор пользователя и то, что работает. Расходятся они ровно в одном случае:
// на время замера секундомер поднимает уровень до обычного, а выбор ждёт
// сброса (powerEffectiveMode). Эконом — стартовый уровень: полная мощность
// нужна, когда с часами работают, а не круглые сутки.
static PowerMode chosen = POWER_DEFAULT_MODE;
static PowerMode mode   = POWER_DEFAULT_MODE;

// Гасить ли экран по ночному окну. Не поле профиля: окно у уровней общее, и
// смена уровня не должна молча возвращать гашение, которое выключили руками.
static bool nightOff = true;

// Идёт обновление по Wi-Fi — радио не спит (powerHoldRadio).
static bool radioHeld = false;

// Мощность передатчика задаётся перечислением, не числом: округляем
// вниз до ближайшего доступного шага, чтобы профиль оставался просто
// числом в dBm и не тянул за собой заголовки Arduino.
static wifi_power_t txPowerFor(int8_t dbm) {
    if (dbm >= 19) return WIFI_POWER_19_5dBm;
    if (dbm >= 17) return WIFI_POWER_17dBm;
    if (dbm >= 15) return WIFI_POWER_15dBm;
    if (dbm >= 13) return WIFI_POWER_13dBm;
    if (dbm >= 11) return WIFI_POWER_11dBm;
    if (dbm >=  8) return WIFI_POWER_8_5dBm;
    return WIFI_POWER_7dBm;
}

// listen_interval — сколько маячков радио пропускает между пробуждениями.
// Точка доступа узнаёт его из запроса на ассоциацию и под него держит
// буфер, поэтому задать его можно только до подключения. Раньше он писался
// в конфиг после связи и при каждой смене режима — и не действовал: радио
// жило с тем, что WiFi.begin() оставил в конфиге (0, то есть 3 по умолчанию
// IDF), до ближайшего переподключения.
//
// Значение одно на все режимы — самое длинное из профилей. Смотрит на него
// только MAX_MODEM, а MAX_MODEM берёт лишь профиль с интервалом больше
// единицы; профиль с единицей работает на MIN_MODEM (см. powerApplyRadio).
// Короче интервала, заявленного точке, радио спать не обязано, так что
// лишнего запаса это не стоит.
void powerPrepareAssociation() {
    uint8_t li = 1;
    for (uint8_t m = POWER_NORMAL; m <= POWER_ECO; m++) {
        uint8_t v = powerProfile((PowerMode)m).listenInterval;
        if (v > li) li = v;
    }
    wifi_config_t cfg{};
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK) {
        cfg.sta.listen_interval = li;
        esp_wifi_set_config(WIFI_IF_STA, &cfg);
    }
}

void powerApplyRadio() {
    if (WiFi.status() != WL_CONNECTED) return;
    const PowerProfile& p = powerProfile(mode);

    WiFi.setTxPower(txPowerFor(p.txDbm));

    // Глубина сна. MAX_MODEM холоднее всех, но входящий пакет ждёт до
    // listen_interval маячков — под секундомером кнопка в браузере отзывалась
    // бы с заметным опозданием. MIN_MODEM просыпается на каждый DTIM (обычно
    // каждый маячок, ~100 мс): это ровно то, что профиль normal имел в виду
    // своим интервалом 1, — только интервал в эфир так и не попадал.
    //
    // Сон не выключается: без него приёмник горит постоянно, около 65 мА на
    // ровном месте. Исключение одно — обновление по Wi-Fi: окно приёма TCP
    // тут 5.7 КБ, и больше мегабайта едет двумя сотнями таких окон, каждое из
    // которых могло бы ждать пробуждения радио. Отсчёт секундомера идёт по
    // millis() и от сна радио не зависит — страдает только доставка команд.
    //
    // На паузе — глубокий сон при любом профиле: счётчик заморожен, торопиться
    // некуда, а уровень normal на паузе держится ради экрана, не ради радио.
    wifi_ps_type_t ps;
    if (radioHeld)                ps = WIFI_PS_NONE;
    else if (stopwatch.running()) ps = WIFI_PS_MIN_MODEM;
    else if (!stopwatch.idle())   ps = WIFI_PS_MAX_MODEM;
    else                          ps = p.listenInterval > 1 ? WIFI_PS_MAX_MODEM
                                                            : WIFI_PS_MIN_MODEM;
    esp_wifi_set_ps(ps);
}

void powerHoldRadio(bool hold) {
    radioHeld = hold;
    powerApplyRadio();
}

// Применить профиль целиком. Радио трогаем только если оно поднято —
// иначе настройки применит main.cpp через powerApplyRadio() после связи.
static void applyProfile() {
    const PowerProfile& p = powerProfile(mode);

    // Яркость — единственный параметр, который берётся от ВЫБРАННОГО уровня,
    // а не от рабочего. Секундомер поднимает уровень до обычного ради одной
    // вещи: профиль normal не знает ночного окна, и экран перестаёт гаснуть по
    // расписанию. Полная яркость при этом ехала прицепом — и стоила дороже
    // всего остального вместе взятого: масштаб 60 % против 100 % по гамме 2.2
    // это 25 % против 78 % тока панели, то есть разница втрое на крупнейшем
    // потребителе. Читаемости она не добавляла: эконом-уровень виден прекрасно.
    displaySetAutoScale(powerProfile(chosen).contrastPct);
    applyAutoBrightness();          // пересчитать контраст под новый масштаб
    powerApplyRadio();
    Serial.printf("Power mode -> %s%s\n", p.name,
                  mode != chosen ? " (held, stopwatch)" : "");
}

void powerBegin() {
    applyProfile();
}

// Процессор с радио — самая крупная статья расхода, 60–80 мА (CLAUDE.md,
// «Электрика»), и всё потому, что он не спит вовсе: loop() ждёт свою паузу
// на полном ходу. Light sleep усыпляет его в каждой такой паузе, радио при
// этом просыпается к маячкам само (modem sleep, powerApplyRadio).
void powerEnableLightSleep() {
#if CONFIG_PM_ENABLE
    // Ноги, которые обязаны держать уровень и во сне. ESP_SLEEP_GPIO_RESET_
    // WORKAROUND в сборке ядра включён, а вместе с tickless он включает и
    // PM_SLP_DISABLE_GPIO: на время каждого light sleep все GPIO изолируются —
    // ни выхода, ни подтяжек. Свободным ногам это на пользу (сотни мкА), а
    // этим — провода в воздухе: CS и RST панели ловили бы помехи (сброс или
    // мусор в памяти кадра), линия WS2812 — ложные биты, I²C без подтяжек —
    // ложный старт. Остальные, включая АЦП на GPIO2, пусть изолируются.
    static const int KEEP_AWAKE_PINS[] = {
#if HAS_DISPLAY
        OLED_CLK_PIN, OLED_DIN_PIN, OLED_DC_PIN, OLED_RST_PIN, OLED_CS_PIN,
#endif
        I2C_SDA_PIN, I2C_SCL_PIN, LED_PIN,
    };
    for (int pin : KEEP_AWAKE_PINS) gpio_sleep_sel_dis((gpio_num_t)pin);

    // Частота в обе стороны одна — та, что выставил setup(). Смену частоты на
    // ходу (DFS) не включаем: выигрыш от неё — только в короткие промежутки
    // бодрствования, а SPI панели (U8g2 через Arduino SPI) ходит мимо драйвера
    // IDF и PM-замков не берёт, так что переживёт ли он смену частоты посреди
    // кадра, пришлось бы проверять отдельно. Сон — отдельная статья, и ради
    // него всё и затевалось.
    esp_pm_config_t pm = {};
    pm.max_freq_mhz       = (int)getCpuFrequencyMhz();
    pm.min_freq_mhz       = pm.max_freq_mhz;
    pm.light_sleep_enable = true;
    esp_err_t err = esp_pm_configure(&pm);
    Serial.printf("PM: light sleep %s\n", err == ESP_OK ? "on" : esp_err_to_name(err));
#endif
}

void powerLoop() {
    // Без троттлинга: старт секундомера должен поднимать уровень сразу, а не
    // через несколько секунд. Сама проверка — пара сравнений, профиль
    // применяется только при смене.
    PowerMode want = powerEffectiveMode(chosen, !stopwatch.idle());
    if (want == mode) return;
    mode = want;
    applyProfile();
}

const char* powerModeName()   { return powerProfile(mode).name; }
PowerMode   powerChosenMode() { return chosen; }
bool        powerIsHeld()     { return mode != chosen; }

void powerSetMode(PowerMode m) {
    chosen = m;

    // Команда принимается всегда, но пока идёт замер — откладывается: гасить
    // экран и ужимать радио посреди отсчёта нельзя. Отказывать при этом
    // незачем, иначе кнопка выглядела бы залипшей; выбор лежит в chosen и
    // вступит в силу со сбросом секундомера.
    mode = powerEffectiveMode(chosen, !stopwatch.idle());
    if (mode != chosen)
        Serial.printf("Power: %s queued, held at normal until stopwatch reset\n",
                      powerProfile(chosen).name);

    applyProfile();
}

uint32_t powerSensorIntervalMs() { return powerProfile(mode).sensorMs; }
bool     powerLedEnabled()       { return powerProfile(mode).led; }

// Порог возврата не выше порога гашения превратил бы гистерезис в генератор:
// ответ переворачивался бы на каждом вызове (см. powerScreenBatteryNext).
static_assert(POWER_SCREEN_ON_PCT > POWER_SCREEN_OFF_PCT,
              "POWER_SCREEN_ON_PCT обязан быть выше POWER_SCREEN_OFF_PCT");

bool powerScreenBatteryOkNow() {
    // Состояние рубежа живёт здесь, а не у вызывающих: спрашивают двое —
    // расписание раз в секунду и команда включения, — и ответ у них обязан
    // быть один. Стартуем с «можно»: иначе часы, вставшие из сна на
    // POWER_WAKE_PCT, держали бы панель тёмной до POWER_SCREEN_ON_PCT.
    static bool ok = true;
    ok = powerScreenBatteryNext(ok, battery.percent, battery.valid,
                                POWER_SCREEN_OFF_PCT, POWER_SCREEN_ON_PCT);
    return ok;
}

void powerSetNightOff(bool enabled) {
    if (enabled == nightOff) return;
    nightOff = enabled;
    Serial.printf("Power: night screen-off %s\n", enabled ? "on" : "off");
}

bool powerNightOffEnabled() { return nightOff; }

bool powerScreenScheduleAllowsNow(int hour) {
    // Проверка здесь, а не в applyAutoBrightness(): расписание спрашивают двое,
    // и команда «включить экран» обязана знать то же самое — иначе ночью она
    // заводила бы подсветку на 30 с при выключенном гашении.
    if (!nightOff) return true;

    // Ночное окно осталось только за экраном: сам уровень от часа не зависит,
    // а подсветке разрешено гореть ровно в «не ночь» — границы те же,
    // вывернутые. От уровня не зависит и окно — снимает его только идущий
    // замер (почему не пауза — в powerScreenAllowed).
    return powerScreenAllowed(stopwatch.running(), hour,
                              POWER_NIGHT_OFF_HOUR, POWER_NIGHT_ON_HOUR);
}

// От рабочего уровня, а не от выбранного, как и окно: под секундомером
// часы живут по обычному профилю целиком.
bool powerScreenAutoOnNow() { return powerProfile(mode).screenAutoOn; }

