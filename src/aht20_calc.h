#pragma once
#include <stdint.h>
#include <math.h>

// ============================================================
//  aht20_calc.h — разбор ответа AHT20, без Arduino и без железа.
//
//  Собирается нативно и покрыт тестами (test/test_native).
//  Сам обмен по I²C — в sensor.cpp.
//
//  Протокол (даташит ASAIR AHT20):
//    • статус:   прочитать 1 байт; бит 3 (0x08) — датчик откалиброван,
//                бит 7 (0x80) — идёт измерение
//    • init:     0xBE 0x08 0x00 — если бит калибровки не стоит
//    • замер:    0xAC 0x33 0x00, ждать ~80 мс, прочитать 7 байт
//    • ответ:    [0] статус
//                [1] влажность  [19:12]
//                [2] влажность  [11:4]
//                [3] влажность  [3:0] | температура [19:16]
//                [4] температура [15:8]
//                [5] температура [7:0]
//                [6] CRC-8 (поли 0x31, старт 0xFF) по байтам 0…5
// ============================================================

#define AHT20_I2C_ADDR   0x38   // фиксированный: SDO у чипа нет
#define AHT20_FRAME_LEN  7

#define AHT20_STATUS_BUSY        0x80
#define AHT20_STATUS_CALIBRATED  0x08

struct Aht20Reading {
    float tempC;          // °C
    float humidityPct;    // % RH
};

enum class Aht20Result : uint8_t {
    Ok,
    Busy,             // замер ещё не закончен — прочитать позже
    BadCrc,           // ответ искажён на шине
    NotCalibrated,    // нужна команда init
    Implausible,      // вне паспортного диапазона датчика
};

// CRC-8, полином 0x31, начальное значение 0xFF — тот же, что у датчиков
// Sensirion (проверочный вектор: {0xBE, 0xEF} → 0x92).
inline uint8_t aht20Crc8(const uint8_t* data, uint8_t len) {
    uint8_t crc = 0xFF;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
    return crc;
}

// Разбор 7-байтного ответа. out трогается только при Ok.
// Порядок проверок важен: у занятого датчика данные ещё прошлые, а CRC
// от них, возможно, сходится — поэтому Busy раньше всего остального.
inline Aht20Result aht20Decode(const uint8_t frame[AHT20_FRAME_LEN],
                               Aht20Reading& out) {
    if (frame[0] & AHT20_STATUS_BUSY)                 return Aht20Result::Busy;
    if (aht20Crc8(frame, 6) != frame[6])              return Aht20Result::BadCrc;
    if (!(frame[0] & AHT20_STATUS_CALIBRATED))        return Aht20Result::NotCalibrated;

    const uint32_t rawH = ((uint32_t)frame[1] << 12) | ((uint32_t)frame[2] << 4)
                        | (frame[3] >> 4);
    const uint32_t rawT = ((uint32_t)(frame[3] & 0x0F) << 16)
                        | ((uint32_t)frame[4] << 8) | frame[5];

    const float t = (float)rawT * 200.0f / 1048576.0f - 50.0f;   // 2^20
    const float h = (float)rawH * 100.0f / 1048576.0f;

    // Паспорт: −40…85 °C. Влажность по построению не выходит из 0…100 %,
    // а температура может — это подстраховка на случай, если мусор на шине
    // случайно сошёлся по CRC (шанс 1 из 256).
    if (t < -40.0f || t > 85.0f)                      return Aht20Result::Implausible;

    out.tempC       = t;
    out.humidityPct = h;
    return Aht20Result::Ok;
}

// ─── Замер в два шага ─────────────────────────────────────
// Команда уходит на одном обороте loop(), ответ читается на одном из
// следующих — не раньше readAtMs. Раньше между ними стоял delay(80) прямо
// в loop(), под appLock: раз в одну-две минуты цикл и веб-сервер стояли
// 80 мс, а секундомер на экране пропускал пару кадров. Пауза ничего не
// делает — датчик мерит сам, — так что ждать её незачем на месте.
//
// Если датчик ответил «занят», чтение откладывается на retryMs, но не больше
// busyRetries раз: дальше замер считается сорвавшимся, иначе зависший в
// «занят» датчик держал бы замер вечно и следующий плановый не начался бы.
//
// Время сравнивается через знаковую разность, как и в остальных отсчётах,
// чтобы ожидание переживало переполнение millis().
struct Aht20Measure {
    bool     active   = false;   // команда отправлена, ответ ещё не разобран
    uint32_t readAtMs = 0;
    uint8_t  busyLeft = 0;

    void begin(uint32_t nowMs, uint32_t measureMs, uint8_t busyRetries) {
        active   = true;
        readAtMs = nowMs + measureMs;
        busyLeft = busyRetries;
    }

    bool readDue(uint32_t nowMs) const {
        return active && (int32_t)(nowMs - readAtMs) >= 0;
    }

    // Сколько ещё ждать до чтения, мс; 0 — пора (или замера нет). Нужно
    // циклу, чтобы не проспать чтение до конца секунды.
    uint32_t msLeft(uint32_t nowMs) const {
        if (!active) return 0;
        int32_t left = (int32_t)(readAtMs - nowMs);
        return left > 0 ? (uint32_t)left : 0;
    }

    // Датчик ответил «занят». true — прочитать ещё раз через retryMs,
    // false — попытки кончились, замер сорвался.
    bool onBusy(uint32_t nowMs, uint32_t retryMs) {
        if (busyLeft == 0) { active = false; return false; }
        busyLeft--;
        readAtMs = nowMs + retryMs;
        return true;
    }

    void finish() { active = false; }
};
