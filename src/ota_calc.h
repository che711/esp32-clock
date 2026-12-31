#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// ============================================================
//  ota_calc.h — принимать ли обновление по Wi-Fi: пароль, заряд
//  и заголовок присланного файла.
//
//  Без Arduino: собирается нативно и покрыто тестами. Приём
//  файла и запись во флеш — в web_api.cpp.
// ============================================================

// Пустой пароль в прошивке — обновление выключено, а не «пускать всех»:
// сборка без secrets.h не должна открывать запись во флеш всей сети.
inline bool otaPasswordOk(const char* expected, const char* given) {
    if (!expected || !*expected || !given) return false;
    return strcmp(expected, given) == 0;
}

// Нет батареи — питание от USB, заряд проверять не у чего.
inline bool otaBatteryOk(uint8_t pct, bool valid, uint8_t minPct) {
    return !valid || pct >= minPct;
}

// Сколько первых байт файла нужно проверке ниже.
static const size_t OTA_HEAD_BYTES = 36;

// Приложение ли это для ESP32-C6. Контрольную сумму проверит esp_ota_end(), но
// её одной мало: рядом с firmware.bin сборка кладёт firmware.factory.bin, а он
// начинается с загрузчика — тоже целого образа для того же чипа. Сумма у
// загрузчика сходится, и часы ушли бы запускать его вместо прошивки. Отличает
// приложение описатель esp_app_desc_t: он лежит в начале первого сегмента, сразу
// за заголовками образа (24 байта) и сегмента (8 байт).
inline bool otaImageLooksRight(const uint8_t* head, size_t len) {
    if (len < OTA_HEAD_BYTES) return false;
    const uint16_t chip = (uint16_t)(head[12] | (head[13] << 8));
    const uint32_t desc = (uint32_t)head[32]         | ((uint32_t)head[33] << 8)
                        | ((uint32_t)head[34] << 16) | ((uint32_t)head[35] << 24);
    return head[0] == 0xE9          // ESP_IMAGE_HEADER_MAGIC
        && chip    == 0x000D        // ESP_CHIP_ID_ESP32C6
        && desc    == 0xABCD5432;   // ESP_APP_DESC_MAGIC_WORD
}
