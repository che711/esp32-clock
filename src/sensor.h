#pragma once
#include <Arduino.h>
#include "weather_calc.h"   // PRESSURE_HISTORY_SIZE + чистая арифметика

// ============================================================
//  sensor.h  —  AHT20 + BMP280: данные и производные расчёты
// ============================================================

struct SensorData {
    // Сырые данные
    float temperature;      // °C — с AHT20 (±0.3), при его молчании — с BMP280 (±1)
    float pressure;         // гПа — BMP280
    bool  valid;            // есть температура И давление

    // Влажность — отдельно от valid: AHT20 может молчать при живом BMP280, и
    // тогда часы остаются часами с барометром, а не «no sensor».
    float humidity;         // % RH, приведена к той же температуре, что и temperature
    bool  humidityValid;

    // Производные
    float pressureMmHg;     // мм.рт.ст.
    float pressureQnh;      // приведённое к морю от HOME_ALTITUDE_M, гПа
    float airDensity;       // кг/м³
    float pressureTrend;    // гПа/ч (+ рост, - падение)
    uint8_t forecastIcon;   // 0=нет данных 1=ясно 2=переменно 3=дождь
};

bool       sensorInit();
// tempOffsetC прибавляется к температуре до производных. Решает её main.cpp:
// датчику незачем знать, горит ли панель.
SensorData sensorRead(float tempOffsetC);

