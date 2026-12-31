#include <unity.h>
#include <string.h>
#include <math.h>
#include "../../src/clock_utils.h"
#include "../../src/display_calc.h"
#include "../../src/battery_calc.h"
#include "../../src/power_calc.h"
#include "../../src/weather_calc.h"
#include "../../src/aht20_calc.h"
#include "../../src/history.h"
#include "../../src/stopwatch.h"
#include "../../src/origin_check.h"
#include "../../src/ota_calc.h"
#include "../../src/schedule_calc.h"
#include "../../src/screen_calc.h"

// ─── Uptime ───────────────────────────────────────────────
void test_uptime_seconds_only() {
    char buf[32];
    formatUptime(45, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("00h 00m 45s", buf);
}

void test_uptime_minutes() {
    char buf[32];
    formatUptime(125, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("00h 02m 05s", buf);
}

void test_uptime_hours() {
    char buf[32];
    formatUptime(3723, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("01h 02m 03s", buf);
}

void test_uptime_days() {
    char buf[32];
    formatUptime(90061, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("1d 01h 01m 01s", buf);
}

void test_uptime_large() {
    char buf[32];
    formatUptime(86400 * 30, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("30d 00h 00m 00s", buf);
}

// ─── Яркость ─────────────────────────────────────────────
void test_brightness_night_22() {
    BrightnessLevel b = brightnessForHour(22);
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_NIGHT, b.contrast);
    TEST_ASSERT_EQUAL_STRING("Night", b.label);
}

void test_brightness_night_3() {
    BrightnessLevel b = brightnessForHour(3);
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_NIGHT, b.contrast);
    TEST_ASSERT_EQUAL_STRING("Night", b.label);
}

void test_brightness_morning() {
    BrightnessLevel b = brightnessForHour(7);
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_MORNING, b.contrast);
    TEST_ASSERT_EQUAL_STRING("Morning", b.label);
}

void test_brightness_day() {
    BrightnessLevel b = brightnessForHour(12);
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_DAY, b.contrast);
    TEST_ASSERT_EQUAL_STRING("Day", b.label);
}

void test_brightness_evening() {
    BrightnessLevel b = brightnessForHour(21);
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_EVENING, b.contrast);
    TEST_ASSERT_EQUAL_STRING("Evening", b.label);
}

// Таблица часов задана на перцептивной шкале, а светимость должна остаться
// той, что была до перехода на гамму: тогда числа уезжали прямо в регистр
// тока. Этот тест и держит пересчёт — иначе таблицу снова однажды прочтут
// как доли тока и ночь опять просядет в тридцать раз.
static void assertAutoLevelDrive(uint8_t level, uint8_t legacyContrast) {
    float want = (float)(legacyContrast + 1) / 256.0f;
    float got  = panelDriveFraction(panelDriveForLevel(level));
    TEST_ASSERT_FLOAT_WITHIN(0.02f, want, got);
}

void test_brightness_levels_keep_pre_gamma_output() {
    assertAutoLevelDrive(CONTRAST_NIGHT,    15);
    assertAutoLevelDrive(CONTRAST_MORNING,  80);
    assertAutoLevelDrive(CONTRAST_EVENING, 120);
    assertAutoLevelDrive(CONTRAST_DAY,     200);
}

// Уровень, на который встаёт «включить экран» при нулевой яркости, обязан быть
// видимым: единица по гамме — это 1/4096 тока, панель на ней неотличима от
// выключенной, и экран числился включённым, оставаясь чёрным.
void test_min_visible_level_is_actually_visible() {
    float f = panelDriveFraction(panelDriveForLevel(CONTRAST_MIN_VISIBLE));
    TEST_ASSERT_TRUE(f > 20.0f * panelDriveFraction(panelDriveForLevel(1)));
    TEST_ASSERT_TRUE(f >= 1.0f / 256.0f);
}

// Часы не встали — уровень всё равно должен быть выставлен, и не максимальный:
// именно на максимуме панель раньше и оставалась без синхронизации NTP.
void test_brightness_no_time_is_not_full_scale() {
    BrightnessLevel b = brightnessNoTime();
    TEST_ASSERT_TRUE(b.contrast > 0);
    TEST_ASSERT_TRUE(b.contrast < CONTRAST_MAX);
    TEST_ASSERT_EQUAL_STRING("No time", b.label);
}

void test_brightness_boundary_6() {
    BrightnessLevel b = brightnessForHour(6);
    TEST_ASSERT_EQUAL_STRING("Morning", b.label);
}

void test_brightness_boundary_8() {
    BrightnessLevel b = brightnessForHour(8);
    TEST_ASSERT_EQUAL_STRING("Day", b.label);
}

void test_brightness_boundary_20() {
    BrightnessLevel b = brightnessForHour(20);
    TEST_ASSERT_EQUAL_STRING("Evening", b.label);
}

void test_brightness_pct_full() {
    TEST_ASSERT_EQUAL_UINT8(78, brightnessPct(200));
}

void test_brightness_pct_night() {
    TEST_ASSERT_EQUAL_UINT8(6, brightnessPct(15));   // 15/255 = 5.88 %, округляем
}

void test_brightness_pct_zero() {
    TEST_ASSERT_EQUAL_UINT8(0, brightnessPct(0));
}

// Ноль — это «выключить», а не «почти не светит»: округление не должно его
// сдвинуть, иначе ползунок в нижнем положении переставал бы гасить панель.
void test_pct_zero_stays_off() {
    TEST_ASSERT_EQUAL_UINT8(0, pctToContrast(0));
    TEST_ASSERT_EQUAL_UINT8(0, pctToContrast(-5));
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_MAX, pctToContrast(100));
    TEST_ASSERT_EQUAL_UINT8(CONTRAST_MAX, pctToContrast(150));
}

// Путь «проценты → уровень → проценты» обязан сходиться на всей шкале. С
// отбрасыванием дробной части он терял единицу на каждом обороте (50 → 127 →
// 49 → 124 → 48): дашборд показывал не то, что выставили, а скрипт, читающий
// brightness_pct и пишущий его обратно, медленно уводил яркость вниз.
void test_pct_contrast_roundtrip_is_stable() {
    for (int pct = 0; pct <= 100; pct++) {
        uint8_t level = pctToContrast(pct);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)pct, brightnessPct(level));
        // и второй оборот не сдвигает уровень
        TEST_ASSERT_EQUAL_UINT8(level, pctToContrast(brightnessPct(level)));
    }
}

// ─── Время ────────────────────────────────────────────────
void test_format_time_normal() {
    char buf[9];
    formatTime(14, 5, 3, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("14:05:03", buf);
}

void test_format_time_midnight() {
    char buf[9];
    formatTime(0, 0, 0, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("00:00:00", buf);
}

void test_format_time_max() {
    char buf[9];
    formatTime(23, 59, 59, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("23:59:59", buf);
}

// ─── Дата ─────────────────────────────────────────────────
void test_format_date() {
    char buf[20];
    formatDate(10, "MAY", 2026, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("10 MAY 2026", buf);
}

void test_format_date_single_digit_day() {
    char buf[20];
    formatDate(1, "JAN", 2026, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("01 JAN 2026", buf);
}

// ─── RSSI ─────────────────────────────────────────────────
void test_rssi_excellent() { TEST_ASSERT_EQUAL_INT(4, rssiToLevel(-45)); }
void test_rssi_good()      { TEST_ASSERT_EQUAL_INT(3, rssiToLevel(-55)); }
void test_rssi_fair()      { TEST_ASSERT_EQUAL_INT(2, rssiToLevel(-65)); }
void test_rssi_poor()      { TEST_ASSERT_EQUAL_INT(1, rssiToLevel(-80)); }

void test_rssi_boundary_50() {
    TEST_ASSERT_EQUAL_INT(4, rssiToLevel(-50));
}
void test_rssi_boundary_51() {
    TEST_ASSERT_EQUAL_INT(3, rssiToLevel(-51));
}

// ─── Секундомер ───────────────────────────────────────────
void test_stopwatch_zero() {
    char buf[16];
    formatStopwatch(0, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("00:00.000", buf);
}

void test_stopwatch_milliseconds() {
    char buf[16];
    formatStopwatch(1500, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("00:01.500", buf);
}

void test_stopwatch_minutes() {
    char buf[16];
    formatStopwatch(65432, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("01:05.432", buf);
}

// Последняя миллисекунда до перехода на формат с часами
void test_stopwatch_before_hour() {
    char buf[16];
    formatStopwatch(3599999, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("59:59.999", buf);
}

// Ровно час — формат меняется на HH:MM:SS, миллисекунды пропадают
void test_stopwatch_exactly_hour() {
    char buf[16];
    formatStopwatch(3600000, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("01:00:00", buf);
}

void test_stopwatch_hours() {
    char buf[16];
    formatStopwatch(3661000, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("01:01:01", buf);
}

void test_stopwatch_many_hours() {
    char buf[16];
    formatStopwatch(36000000UL, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("10:00:00", buf);
}

// drawOLED() режет строку по 5-му символу: "MM:SS" крупным шрифтом,
// хвост — мелким. Инвариант обоих форматов: ровно 5 символов до разделителя
// и не длиннее 4 символов после. Ломается — едет вся раскладка экрана.
void test_stopwatch_split_layout() {
    char buf[16];
    const uint32_t samples[] = { 0, 1500, 3599999, 3600000, 36000000UL };
    for (unsigned i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        formatStopwatch(samples[i], buf, sizeof(buf));
        TEST_ASSERT_TRUE(buf[5] == '.' || buf[5] == ':');
        TEST_ASSERT_TRUE(strlen(buf + 5) <= 4);
    }
}

// ─── Секундомер: автомат ──────────────────────────────────
void test_sw_starts_idle() {
    Stopwatch sw;
    TEST_ASSERT_TRUE(sw.idle());
    TEST_ASSERT_FALSE(sw.running());
    TEST_ASSERT_EQUAL_UINT32(0, sw.elapsed(123456));
}

void test_sw_runs_from_start_moment() {
    Stopwatch sw;
    TEST_ASSERT_TRUE(sw.start(1000));
    TEST_ASSERT_TRUE(sw.running());
    TEST_ASSERT_EQUAL_UINT32(0,    sw.elapsed(1000));
    TEST_ASSERT_EQUAL_UINT32(2500, sw.elapsed(3500));
}

// Повторный старт не должен сбивать точку отсчёта
void test_sw_restart_is_noop() {
    Stopwatch sw;
    sw.start(1000);
    TEST_ASSERT_FALSE(sw.start(5000));
    TEST_ASSERT_EQUAL_UINT32(4000, sw.elapsed(5000));
}

void test_sw_pause_freezes() {
    Stopwatch sw;
    sw.start(1000);
    TEST_ASSERT_TRUE(sw.pause(4000));
    TEST_ASSERT_EQUAL_UINT32(3000, sw.elapsed(4000));
    TEST_ASSERT_EQUAL_UINT32(3000, sw.elapsed(999999));   // время идёт, счётчик — нет
}

void test_sw_pause_when_not_running() {
    Stopwatch sw;
    TEST_ASSERT_FALSE(sw.pause(1000));       // на месте
    sw.start(1000);
    sw.pause(2000);
    TEST_ASSERT_FALSE(sw.pause(3000));       // уже на паузе
    TEST_ASSERT_EQUAL_UINT32(1000, sw.elapsed(3000));
}

// Возобновление продолжает счёт с накопленного, а не с нуля
void test_sw_resume_accumulates() {
    Stopwatch sw;
    sw.start(1000);
    sw.pause(3000);                          // накоплено 2000
    TEST_ASSERT_TRUE(sw.start(10000));
    TEST_ASSERT_EQUAL_UINT32(2000, sw.elapsed(10000));
    TEST_ASSERT_EQUAL_UINT32(2500, sw.elapsed(10500));
    sw.pause(11000);
    TEST_ASSERT_EQUAL_UINT32(3000, sw.elapsed(99999));
}

void test_sw_reset_clears() {
    Stopwatch sw;
    sw.start(1000);
    sw.pause(5000);
    sw.reset();
    TEST_ASSERT_TRUE(sw.idle());
    TEST_ASSERT_EQUAL_UINT32(0, sw.elapsed(9000));
    // после сброса запускается как новый
    sw.start(20000);
    TEST_ASSERT_EQUAL_UINT32(1000, sw.elapsed(21000));
}

void test_sw_reset_while_running() {
    Stopwatch sw;
    sw.start(1000);
    sw.reset();
    TEST_ASSERT_TRUE(sw.idle());
    TEST_ASSERT_EQUAL_UINT32(0, sw.elapsed(50000));
}

// millis() переполняется каждые ~49 суток; беззнаковая арифметика
// обязана пережить это без скачка показаний
void test_sw_survives_millis_overflow() {
    Stopwatch sw;
    sw.start(0xFFFFF000UL);
    TEST_ASSERT_EQUAL_UINT32(0x1100UL, sw.elapsed(0x00000100UL));
}

// Веб-интерфейс получает состояние числом в поле sw_state —
// значения менять нельзя, иначе кнопки в браузере поедут
// ─── Номер замера (gen) ──────────────────────────────────
// Круги живут в браузере, устройство о них не знает. Отличить «связь моргнула,
// замер тот же» от «замер начали заново» можно только по этому номеру, поэтому
// правило, когда он меняется, а когда нет, закреплено тестами.

// Пауза и продолжение — тот же замер: круги обязаны пережить их.
void test_sw_gen_survives_pause_resume() {
    Stopwatch sw;
    sw.start(1000);
    uint32_t gen = sw.gen;
    sw.pause(2000);
    TEST_ASSERT_EQUAL_UINT32(gen, sw.gen);
    sw.start(3000);
    TEST_ASSERT_EQUAL_UINT32(gen, sw.gen);
}

// Повторный старт на ходу ничего не меняет — не меняет и номер.
void test_sw_gen_unchanged_on_restart_noop() {
    Stopwatch sw;
    sw.start(1000);
    uint32_t gen = sw.gen;
    sw.start(1500);
    TEST_ASSERT_EQUAL_UINT32(gen, sw.gen);
}

// Сброс и старт из простоя — уже другой замер.
void test_sw_gen_changes_on_new_run() {
    Stopwatch sw;
    sw.start(1000);
    uint32_t first = sw.gen;
    sw.reset();
    TEST_ASSERT_NOT_EQUAL(first, sw.gen);
    uint32_t afterReset = sw.gen;
    sw.start(2000);
    TEST_ASSERT_NOT_EQUAL(afterReset, sw.gen);
    TEST_ASSERT_NOT_EQUAL(first, sw.gen);
}

// Номер не переиспользуется: подряд идущие замеры различимы между собой.
void test_sw_gen_is_unique_per_run() {
    Stopwatch sw;
    uint32_t seen[4];
    for (int i = 0; i < 4; i++) {
        sw.start(1000 * (i + 1));
        seen[i] = sw.gen;
        sw.reset();
    }
    for (int i = 0; i < 4; i++)
        for (int j = i + 1; j < 4; j++)
            TEST_ASSERT_NOT_EQUAL(seen[i], seen[j]);
}

void test_sw_state_codes_are_stable() {
    TEST_ASSERT_EQUAL_UINT8(0, (uint8_t)Stopwatch::IDLE);
    TEST_ASSERT_EQUAL_UINT8(1, (uint8_t)Stopwatch::RUNNING);
    TEST_ASSERT_EQUAL_UINT8(2, (uint8_t)Stopwatch::PAUSED);
}

// ─── Батарея ──────────────────────────────────────────────
void test_battery_full() {
    TEST_ASSERT_EQUAL_UINT8(100, batteryVoltageToPercent(4.20f));
}

void test_battery_above_full() {
    TEST_ASSERT_EQUAL_UINT8(100, batteryVoltageToPercent(4.25f));
}

void test_battery_empty() {
    TEST_ASSERT_EQUAL_UINT8(0, batteryVoltageToPercent(3.00f));
}

void test_battery_below_empty() {
    TEST_ASSERT_EQUAL_UINT8(0, batteryVoltageToPercent(2.50f));
}

// Узловая точка кривой. 3.82 В — середина плато, и после подъёма нуля до
// 3.65 В она означает уже 46 %, а не 50: шкала та же ёмкость раскладывает
// на более короткий диапазон напряжений.
void test_battery_curve_point() {
    TEST_ASSERT_EQUAL_UINT8(46, batteryVoltageToPercent(3.82f));
}

// Ноль шкалы поднят до 3.65 В ради ресурса банки: глубокий разряд Li-ion
// стоит циклов, а железо всё равно живёт до ~3.55 В — запас остаётся
void test_battery_curve_zero_protects_the_cell() {
    TEST_ASSERT_EQUAL_UINT8(0, batteryVoltageToPercent(3.65f));
    TEST_ASSERT_EQUAL_UINT8(0, batteryVoltageToPercent(3.60f));
    TEST_ASSERT_EQUAL_UINT8(0, batteryVoltageToPercent(3.50f));
    // ...и остаётся ненулевой над порогом — иначе шкала обрывалась бы раньше
    TEST_ASSERT_TRUE(batteryVoltageToPercent(3.66f) > 0);
}

// Хвост должен быть растянут, а не поджат: на пункт шкалы внизу приходится
// заметно больше милливольт, чем шумит АЦП, иначе индикатор дрожит на месте.
// Между 3.74 В и 3.68 В — десять пунктов, то есть 6 мВ на пункт (было 2 мВ),
// ниже — ещё положе. Проверяем только хвост: середина кривой круче по
// физике элемента (на плато 3.77…3.79 В лежат целых десять процентов),
// и растягивать её было бы не честнее, а наоборот.
void test_battery_tail_is_not_steeper_than_adc_noise() {
    const int NOISE_MV = 4;              // шум медианы набора — единицы мВ
    for (int mv = 3650; mv + NOISE_MV <= 3740; mv++) {
        uint8_t lo = batteryVoltageToPercent(mv / 1000.0f);
        uint8_t hi = batteryVoltageToPercent((mv + NOISE_MV) / 1000.0f);
        TEST_ASSERT_TRUE_MESSAGE(hi - lo <= 1,
                                 "хвост кривой круче одного пункта на 4 мВ");
    }
}

// Середина отрезка 3.70В(5%)…3.74В(13%) — проверяем интерполяцию
void test_battery_interpolation() {
    TEST_ASSERT_UINT8_WITHIN(1, 9, batteryVoltageToPercent(3.72f));
}

// Рубежи заданы в процентах, но настраивались по напряжению. Кривая и
// config.h должны сходиться: предупреждение раньше гашения, и оба выше
// отсечки железа (~3.55 В). Режимов среди рубежей больше нет — заряд трогает
// только экран и предупреждение.
void test_battery_thresholds_land_where_intended() {
    // POWER_SCREEN_OFF_PCT = 5 % должен приходиться ровно на 3.70 В: панель
    // снимается с банки там, а не на 3.60, как было с прежним нулём
    TEST_ASSERT_EQUAL_UINT8(5, batteryVoltageToPercent(3.70f));
    // BATTERY_CRITICAL_PCT = 20 % — перечёркнутая батарея, около 3.76 В
    TEST_ASSERT_UINT8_WITHIN(1, 20, batteryVoltageToPercent(3.76f));
}

// Кривая обязана быть монотонной: выше напряжение — не меньше процент
void test_battery_monotonic() {
    uint8_t prev = 0;
    for (int mv = 3000; mv <= 4200; mv += 10) {
        uint8_t pct = batteryVoltageToPercent(mv / 1000.0f);
        TEST_ASSERT_TRUE(pct >= prev);
        prev = pct;
    }
    TEST_ASSERT_EQUAL_UINT8(100, prev);
}

// Пересчёт процентов в мА·ч: сотня шкалы — это вся доступная ёмкость
void test_battery_mah_scale_is_usable_capacity() {
    TEST_ASSERT_EQUAL_UINT16(3300, batteryRemainingMah(100, 3300));
    TEST_ASSERT_EQUAL_UINT16(1650, batteryRemainingMah(50,  3300));
    TEST_ASSERT_EQUAL_UINT16(0,    batteryRemainingMah(0,   3300));
}

// Битый процент выше сотни не должен давать больше полной банки
void test_battery_mah_clamps_above_full() {
    TEST_ASSERT_EQUAL_UINT16(3300, batteryRemainingMah(200, 3300));
}

void test_battery_plausible_usb() {
    TEST_ASSERT_FALSE(batteryVoltagePlausible(0.0f));    // вход висит в воздухе
    TEST_ASSERT_FALSE(batteryVoltagePlausible(2.79f));
    TEST_ASSERT_FALSE(batteryVoltagePlausible(4.61f));
    TEST_ASSERT_FALSE(batteryVoltagePlausible(5.00f));   // делитель цепляет не банку
}

void test_battery_plausible_battery() {
    TEST_ASSERT_TRUE(batteryVoltagePlausible(2.80f));
    TEST_ASSERT_TRUE(batteryVoltagePlausible(3.70f));
    TEST_ASSERT_TRUE(batteryVoltagePlausible(4.60f));
}

// Полная банка на зарядке плюс поправка BATTERY_CAL с середины разряда:
// 4.20 В превращаются в 4.31–4.33, и это ещё батарея, а не «АКБ снята»
void test_battery_plausible_full_with_calibration() {
    TEST_ASSERT_TRUE(batteryVoltagePlausible(4.20f * 1.027f));
    TEST_ASSERT_TRUE(batteryVoltagePlausible(4.25f * 1.03f));
}

// Выше кривой уже некуда: 100 % отдаём и на границе правдоподобия
void test_battery_percent_saturates_above_curve() {
    TEST_ASSERT_EQUAL_UINT8(100, batteryVoltageToPercent(4.31f));
    TEST_ASSERT_EQUAL_UINT8(100, batteryVoltageToPercent(4.60f));
}

// ─── Батарея: фильтр замеров ─────────────────────────────
void test_battery_median_odd() {
    uint32_t v[5] = { 1950, 1948, 1600, 1952, 1949 };   // 1600 — провал от Wi-Fi
    TEST_ASSERT_EQUAL_UINT32(1949, batteryMedianMv(v, 5));
}

void test_battery_median_even() {
    uint32_t v[4] = { 1950, 1946, 1948, 1952 };         // среднее двух средних
    TEST_ASSERT_EQUAL_UINT32(1949, batteryMedianMv(v, 4));
}

void test_battery_median_sorts_in_place() {
    uint32_t v[4] = { 30, 10, 40, 20 };
    batteryMedianMv(v, 4);
    TEST_ASSERT_EQUAL_UINT32(10, v[0]);
    TEST_ASSERT_EQUAL_UINT32(40, v[3]);
}

void test_battery_median_empty() {
    TEST_ASSERT_EQUAL_UINT32(0, batteryMedianMv(nullptr, 0));
}

// Пачка провалов не сдвигает медиану, пока их меньше половины набора
void test_battery_median_ignores_minority_dips() {
    uint32_t v[9] = { 1950, 1950, 1951, 1600, 1580, 1620, 1949, 1950, 1951 };
    TEST_ASSERT_EQUAL_UINT32(1950, batteryMedianMv(v, 9));
}

void test_battery_smooth_pulls_toward_fresh() {
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 3.910f, batterySmooth(3.900f, 4.000f, 0.10f));
}

void test_battery_smooth_zero_alpha_holds() {
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 3.900f, batterySmooth(3.900f, 4.000f, 0.0f));
}

// Единичный выброс за 16 наборов сдвигает результат меньше чем на 10 мВ
void test_battery_smooth_suppresses_single_spike() {
    float v = 3.900f;
    v = batterySmooth(v, 3.700f, 0.10f);
    for (int i = 0; i < 15; i++) v = batterySmooth(v, 3.900f, 0.10f);
    TEST_ASSERT_FLOAT_WITHIN(0.010f, 3.900f, v);
}

void test_battery_jump_detects_usb_unplug() {
    TEST_ASSERT_TRUE(batteryJumped(4.010f, 3.700f, 0.25f));
    TEST_ASSERT_TRUE(batteryJumped(3.700f, 4.010f, 0.25f));   // и в обратную сторону
}

void test_battery_jump_ignores_noise() {
    TEST_ASSERT_FALSE(batteryJumped(3.900f, 3.870f, 0.25f));
    TEST_ASSERT_FALSE(batteryJumped(3.900f, 3.900f, 0.25f));
}

// ─── Яркость: уровень шкалы → регистры тока SSD1322 ──────
// Максимум шкалы — максимум обоих регистров
void test_drive_full_scale() {
    PanelDrive d = panelDriveForLevel(255);
    TEST_ASSERT_EQUAL_UINT8(15,  d.master);
    TEST_ASSERT_EQUAL_UINT8(255, d.contrast);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, panelDriveFraction(d));
}

// Нижняя ступень — 1/4096 полного тока, а не 1/256: ради этого и заведён
// master-регистр, иначе между «выключено» и минимумом зияет провал
void test_drive_bottom_step_is_far_below_contrast_floor() {
    PanelDrive d = panelDriveForLevel(1);
    TEST_ASSERT_EQUAL_UINT8(0, d.master);
    TEST_ASSERT_TRUE(panelDriveFraction(d) < 1.0f / 256.0f);
}

// Шкала монотонна: ползунок вверх не должен нигде притушивать экран
void test_drive_is_monotonic() {
    float prev = -1.0f;
    for (int lv = 0; lv <= 255; lv++) {
        float f = panelDriveFraction(panelDriveForLevel((uint8_t)lv));
        TEST_ASSERT_TRUE(f >= prev);
        prev = f;
    }
}

// Середина шкалы — заметно меньше половины тока: восприятие нелинейно,
// линейная шкала оставляла бы почти всю разницу на нижних процентах
void test_drive_midpoint_is_gamma_corrected() {
    float f = panelDriveFraction(panelDriveForLevel(128));
    TEST_ASSERT_TRUE(f > 0.15f);
    TEST_ASSERT_TRUE(f < 0.30f);
}

// Регистры не выходят за диапазон, который принимает панель
void test_drive_registers_in_range() {
    for (int lv = 0; lv <= 255; lv++) {
        PanelDrive d = panelDriveForLevel((uint8_t)lv);
        TEST_ASSERT_TRUE(d.master <= 15);
        TEST_ASSERT_TRUE(panelDriveFraction(d) > 0.0f);
    }
}

// ─── Мигание знака разряда ───────────────────────────────
// Выше порога знак горит ровно: мигание — это отдельная ступень тревоги,
// и начинаться она должна на своём проценте, а не на пороге самого знака
void test_batt_warn_steady_above_blink_threshold() {
    TEST_ASSERT_TRUE(battWarnVisible(20, 0, 15));
    TEST_ASSERT_TRUE(battWarnVisible(20, 1, 15));
    TEST_ASSERT_TRUE(battWarnVisible(16, 1, 15));
}

// На пороге и ниже — секунда через секунду, фаза по парности секунды кадра
void test_batt_warn_blinks_at_and_below_threshold() {
    TEST_ASSERT_TRUE(battWarnVisible(15, 100, 15));
    TEST_ASSERT_FALSE(battWarnVisible(15, 101, 15));
    TEST_ASSERT_TRUE(battWarnVisible(0, 102, 15));
    TEST_ASSERT_FALSE(battWarnVisible(0, 103, 15));
}

// Скважность ровно половина: «секунда на секунду» — это не «мелькнул и погас»
void test_batt_warn_blink_duty_is_half() {
    int on = 0;
    for (uint32_t s = 0; s < 60; s++) if (battWarnVisible(10, s, 15)) on++;
    TEST_ASSERT_EQUAL_INT(30, on);
}

// Соседние секунды всегда в разных фазах: знак не должен застревать
// зажжённым или погашенным на два кадра подряд
void test_batt_warn_blink_alternates_every_second() {
    for (uint32_t s = 0; s < 1000; s++)
        TEST_ASSERT_NOT_EQUAL(battWarnVisible(5, s, 15),
                              battWarnVisible(5, s + 1, 15));
}

// ─── Энергосбережение: профили и расписание ──────────────
void test_power_profile_names() {
    TEST_ASSERT_EQUAL_STRING("normal", powerProfile(POWER_NORMAL).name);
    TEST_ASSERT_EQUAL_STRING("eco",    powerProfile(POWER_ECO).name);
}

void test_power_profile_tightens_with_level() {
    TEST_ASSERT_TRUE(powerProfile(POWER_ECO).sensorMs > powerProfile(POWER_NORMAL).sensorMs);
    TEST_ASSERT_TRUE(powerProfile(POWER_ECO).contrastPct < powerProfile(POWER_NORMAL).contrastPct);
    TEST_ASSERT_TRUE(powerProfile(POWER_ECO).listenInterval > powerProfile(POWER_NORMAL).listenInterval);
    TEST_ASSERT_TRUE(powerProfile(POWER_ECO).txDbm < powerProfile(POWER_NORMAL).txDbm);
}

// Зажигать экран сам вправе только обычный уровень — в том числе поднятый
// секундомером; эконом после ночи и после рубежа по заряду ждёт кнопки
void test_power_profile_auto_on_only_in_normal() {
    TEST_ASSERT_TRUE(powerProfile(POWER_NORMAL).screenAutoOn);
    TEST_ASSERT_FALSE(powerProfile(POWER_ECO).screenAutoOn);
    TEST_ASSERT_TRUE(powerProfile(powerEffectiveMode(POWER_ECO, true)).screenAutoOn);
}

void test_power_profile_bad_index_is_normal() {
    TEST_ASSERT_EQUAL_STRING("normal", powerProfile((PowerMode)99).name);
}

void test_window_plain() {
    TEST_ASSERT_TRUE(hourInWindow(7, 7, 23));
    TEST_ASSERT_TRUE(hourInWindow(22, 7, 23));
    TEST_ASSERT_FALSE(hourInWindow(23, 7, 23));   // верхняя граница не входит
    TEST_ASSERT_FALSE(hourInWindow(6, 7, 23));
}

void test_window_over_midnight() {
    TEST_ASSERT_TRUE(hourInWindow(23, 22, 6));
    TEST_ASSERT_TRUE(hourInWindow(2, 22, 6));
    TEST_ASSERT_FALSE(hourInWindow(12, 22, 6));
}

void test_window_whole_day() {
    TEST_ASSERT_TRUE(hourInWindow(0, 7, 7));
    TEST_ASSERT_TRUE(hourInWindow(13, 7, 7));
}

// Ночное окно общее для уровней: без замера экран следует ему всегда
void test_power_screen_follows_window() {
    TEST_ASSERT_FALSE(powerScreenAllowed(false, 3, 7, 23));
    TEST_ASSERT_FALSE(powerScreenAllowed(false, 23, 6, 22));   // 23:00 — уже ночь
    TEST_ASSERT_TRUE(powerScreenAllowed(false, 12, 7, 23));
}

// Экран гасится по заряду независимо от режима и часа
void test_power_screen_off_on_critical_charge() {
    TEST_ASSERT_FALSE(powerScreenAllowedAt(false, 12, 7, 23, 5, true, 5));
    TEST_ASSERT_FALSE(powerScreenAllowedAt(false, 12, 7, 23, 2, true, 5));
}

void test_power_screen_on_above_critical() {
    TEST_ASSERT_TRUE(powerScreenAllowedAt(false, 12, 7, 23, 6, true, 5));
}

// На USB заряда не знаем — порог не применяем
void test_power_screen_ignores_critical_without_battery() {
    TEST_ASSERT_TRUE(powerScreenAllowedAt(false, 12, 7, 23, 0, false, 5));
}

// Расписание эконома при живом заряде продолжает действовать
// Рубеж по заряду обязан считаться без часа: он вынесен из расписания именно
// затем, чтобы работать и тогда, когда время не синхронизировалось.
void test_power_screen_battery_gate_needs_no_hour() {
    TEST_ASSERT_FALSE(powerScreenBatteryOk(5, true, 5));
    TEST_ASSERT_FALSE(powerScreenBatteryOk(0, true, 5));
    TEST_ASSERT_TRUE(powerScreenBatteryOk(6, true, 5));
    TEST_ASSERT_TRUE(powerScreenBatteryOk(0, false, 5));   // банки нет — не наш случай
}

void test_power_screen_critical_and_schedule_combine() {
    TEST_ASSERT_FALSE(powerScreenAllowedAt(false, 3, 7, 23, 80, true, 5));
    TEST_ASSERT_TRUE(powerScreenAllowedAt(false, 12, 7, 23, 80, true, 5));
    TEST_ASSERT_FALSE(powerScreenAllowedAt(false, 12, 7, 23, 4, true, 5));
}

// Секундомер поднимает уровень поверх выбранного: замер запускают, чтобы на
// него смотреть, а зафиксированный эконом ночью гасит экран по расписанию.
void test_power_stopwatch_beats_choice() {
    TEST_ASSERT_EQUAL(POWER_NORMAL, powerEffectiveMode(POWER_ECO, true));
    TEST_ASSERT_EQUAL(POWER_NORMAL, powerEffectiveMode(POWER_NORMAL, true));
}

// Выбор не теряется — он возвращается со сбросом замера
void test_power_choice_restored_after_stopwatch() {
    TEST_ASSERT_EQUAL(POWER_ECO,    powerEffectiveMode(POWER_ECO, false));
    TEST_ASSERT_EQUAL(POWER_NORMAL, powerEffectiveMode(POWER_NORMAL, false));
}

// Расхождение «выбрано / работает» бывает ровно в одном случае, и это замер:
// заряд режим больше не выбирает, третьего уровня нет
void test_power_hold_happens_only_under_stopwatch() {
    TEST_ASSERT_TRUE (powerEffectiveMode(POWER_ECO,    true)  != POWER_ECO);
    TEST_ASSERT_TRUE (powerEffectiveMode(POWER_ECO,    false) == POWER_ECO);
    TEST_ASSERT_TRUE (powerEffectiveMode(POWER_NORMAL, true)  == POWER_NORMAL);
}

// Замер поднимает уровень ради расписания экрана — и только ради него.
// Яркость должна остаться от выбранного уровня: панель крупнейший потребитель,
// и полные 100 % масштаба ехали прицепом, ничего не добавляя к читаемости.
// Тест держит оба конца связки: окно снимается, а масштаб яркости расходится.
void test_power_stopwatch_lifts_schedule_not_brightness() {
    const PowerMode chosen  = POWER_ECO;
    const PowerMode running = powerEffectiveMode(chosen, true);

    TEST_ASSERT_EQUAL(POWER_NORMAL, running);
    // ...а масштаб яркости обязан отличаться, иначе экономить нечего
    TEST_ASSERT_TRUE(powerProfile(chosen).contrastPct < powerProfile(running).contrastPct);
    TEST_ASSERT_EQUAL_UINT8(60,  powerProfile(chosen).contrastPct);
    TEST_ASSERT_EQUAL_UINT8(100, powerProfile(running).contrastPct);
}

// Экран под идущим замером горит в любой час
void test_power_screen_on_at_night_while_stopwatch_runs() {
    TEST_ASSERT_TRUE(powerScreenAllowed(true, 3, 6, 22));    // 03:00, ночь
    TEST_ASSERT_TRUE(powerScreenAllowed(true, 23, 6, 22));   // 23:00
    // Без замера тот же час экран гасит — правило именно про замер
    TEST_ASSERT_FALSE(powerScreenAllowed(false, 3, 6, 22));
}

// Замер на паузе окно не снимает, хотя уровень держит обычным: забытая
// вечером пауза не должна светить экраном до утра
void test_power_screen_off_at_night_on_stopwatch_pause() {
    Stopwatch sw;
    sw.start(1000);
    sw.pause(2000);
    TEST_ASSERT_EQUAL(POWER_NORMAL, powerEffectiveMode(POWER_ECO, !sw.idle()));
    TEST_ASSERT_FALSE(powerScreenAllowed(sw.running(), 22, 6, 22));
    TEST_ASSERT_FALSE(powerScreenAllowed(sw.running(), 3, 6, 22));
}

// ─── Глубокий сон на пустой банке ─────────────────────────
// Ноль шкалы — команда «стоп»: ниже него часы перестают тянуть из элемента
void test_power_sleeps_at_zero() {
    TEST_ASSERT_TRUE (powerShouldSleep(0, true, 0));
    TEST_ASSERT_FALSE(powerShouldSleep(1, true, 0));
    TEST_ASSERT_FALSE(powerShouldSleep(50, true, 0));
}

// На USB процентов нет — усыплять не за что, иначе часы без батареи
// уснули бы навсегда
void test_power_never_sleeps_without_battery() {
    TEST_ASSERT_FALSE(powerShouldSleep(0, false, 0));
}

// Порог пробуждения выше порога засыпания, и это обязательно: во сне банка
// отдыхает и напряжение подрастает само. Без запаса часы вставали бы на этом
// отскоке, тут же садились и грузились по кругу.
void test_power_wake_threshold_has_margin() {
    TEST_ASSERT_FALSE(powerShouldWake(0,  true, 10));   // заснули здесь
    TEST_ASSERT_FALSE(powerShouldWake(5,  true, 10));   // отскок — мало
    TEST_ASSERT_FALSE(powerShouldWake(9,  true, 10));
    TEST_ASSERT_TRUE (powerShouldWake(10, true, 10));   // зарядка — встаём
    TEST_ASSERT_TRUE (powerShouldWake(80, true, 10));
}

// Батарею вынули во сне и включили от USB — надо вставать, а не спать дальше
void test_power_wakes_when_battery_gone() {
    TEST_ASSERT_TRUE(powerShouldWake(0, false, 10));
}

// Пороги не должны пересечься: сон строго ниже пробуждения, иначе цикл
void test_power_sleep_and_wake_do_not_overlap() {
    for (uint8_t pct = 0; pct <= 100; pct++) {
        bool sleeps = powerShouldSleep(pct, true, 0);
        bool wakes  = powerShouldWake(pct, true, 10);
        TEST_ASSERT_FALSE_MESSAGE(sleeps && wakes, "заряд и усыпляет, и будит");
    }
}

void test_power_mode_from_name() {
    PowerMode m = POWER_NORMAL;
    TEST_ASSERT_TRUE(powerModeFromName("eco", &m));
    TEST_ASSERT_EQUAL(POWER_ECO, m);
    TEST_ASSERT_TRUE(powerModeFromName("normal", &m));
    TEST_ASSERT_EQUAL(POWER_NORMAL, m);
}

void test_power_mode_from_name_rejects_garbage() {
    PowerMode m = POWER_ECO;
    TEST_ASSERT_FALSE(powerModeFromName("turbo", &m));
    TEST_ASSERT_FALSE(powerModeFromName("", &m));
    TEST_ASSERT_FALSE(powerModeFromName(nullptr, &m));
    TEST_ASSERT_EQUAL(POWER_ECO, m);              // при отказе не трогаем
}

// Убранный уровень не должен вернуться опечаткой в конфиге или запросом из
// браузера: имени "survival" больше нет, и API обязан его отвергнуть
void test_power_mode_from_name_rejects_removed_survival() {
    PowerMode m = POWER_ECO;
    TEST_ASSERT_FALSE(powerModeFromName("survival", &m));
    TEST_ASSERT_EQUAL(POWER_ECO, m);
}

// ─── Расписание экрана ────────────────────────────────────
// Шаг расписания в двух режимах. Входы tick() — battOk, schedOk, dayOk,
// autoOn, panelOn; у эконома окно и день совпадают, у обычного окна нет.
static ScreenStep ecoTick(ScreenSchedule& sc, uint32_t ms, bool day, bool panel,
                          bool batt = true) {
    return sc.tick(ms, batt, day, day, false, panel);
}
static ScreenStep normalTick(ScreenSchedule& sc, uint32_t ms, bool day, bool panel,
                             bool batt = true) {
    return sc.tick(ms, batt, true, day, true, panel);
}

// Окно закрылось — горящую панель гасим
void test_screen_window_close_turns_panel_off() {
    ScreenSchedule sc;
    ScreenStep st = ecoTick(sc, 1000, false, true);
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, st.action);
    TEST_ASSERT_FALSE(st.peekExpired);
}

// На старте фронта нет: панель, погашенную до первого шага, утро само не
// зажигает — иначе любая перезагрузка днём отменяла бы ручное выключение
void test_screen_no_edge_on_first_step() {
    ScreenSchedule sc;
    TEST_ASSERT_EQUAL(SCREEN_KEEP, normalTick(sc, 1000, true, false).action);
}

// Утро зажигает панель один раз, на самом фронте, а не на каждом шаге:
// иначе выключение кнопкой днём отменялось бы через секунду
void test_screen_normal_morning_turns_on_once() {
    ScreenSchedule sc;
    normalTick(sc, 1000, false, false);                              // ночь
    TEST_ASSERT_EQUAL(SCREEN_TURN_ON, normalTick(sc, 2000, true, false).action);
    TEST_ASSERT_EQUAL(SCREEN_KEEP,    normalTick(sc, 3000, true, false).action);
}

// Воскресенье 4 октября: в обычном режиме выключили кнопкой — утром экран
// обязан загореться сам. Окна у обычного режима нет, и раньше утро для него
// не наступало вовсе
void test_screen_normal_manual_off_returns_next_morning() {
    ScreenSchedule sc;
    normalTick(sc, 1000, true, true);                   // день, панель горит
    sc.requestOff();                                    // погасили из дашборда
    TEST_ASSERT_EQUAL(SCREEN_KEEP, normalTick(sc, 2000, true,  false).action);
    TEST_ASSERT_EQUAL(SCREEN_KEEP, normalTick(sc, 3000, false, false).action);  // 22:00
    TEST_ASSERT_EQUAL(SCREEN_TURN_ON, normalTick(sc, 4000, true, false).action); // 6:00
}

// Эконом ночью гасит панель, а утром её не зажигает: включают сами
void test_screen_eco_morning_waits_for_button() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, true, true);                                      // день
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, ecoTick(sc, 2000, false, true).action);  // 22:00
    TEST_ASSERT_EQUAL(SCREEN_KEEP,     ecoTick(sc, 3000, true,  false).action); // 6:00
    TEST_ASSERT_EQUAL(SCREEN_KEEP,     ecoTick(sc, 4000, true,  false).action);
    TEST_ASSERT_EQUAL(SCREEN_REFUSED_NONE, sc.requestOn(5000, true, false, false, 30000));
    TEST_ASSERT_FALSE(sc.peeking());                    // днём — без таймера
}

// И выключенную кнопкой днём панель эконом утром не трогает
void test_screen_eco_manual_off_stays_off() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, true, true);
    sc.requestOff();
    TEST_ASSERT_EQUAL(SCREEN_KEEP, ecoTick(sc, 2000, true,  false).action);
    TEST_ASSERT_EQUAL(SCREEN_KEEP, ecoTick(sc, 3000, false, false).action);    // 22:00
    TEST_ASSERT_EQUAL(SCREEN_KEEP, ecoTick(sc, 4000, true,  false).action);    // 6:00
}

// Заряд вернулся выше рубежа — обычный режим зажигает панель сам, эконом
// ждёт кнопки, как и после ночи
void test_screen_battery_return_turns_on_only_in_normal() {
    ScreenSchedule n;
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, normalTick(n, 1000, true, true,  false).action);
    TEST_ASSERT_EQUAL(SCREEN_TURN_ON,  normalTick(n, 2000, true, false, true).action);

    ScreenSchedule e;
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, ecoTick(e, 1000, true, true,  false).action);
    TEST_ASSERT_EQUAL(SCREEN_KEEP,     ecoTick(e, 2000, true, false, true).action);
}

// Утро, наступившее в экономе, обычному режиму после переключения не
// достаётся: иначе экран вспыхивал бы среди дня от давно прошедшего фронта
void test_screen_morning_in_eco_not_replayed_in_normal() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, false, false);                    // ночь в экономе
    ecoTick(sc, 2000, true,  false);                    // 6:00, ждём кнопки
    TEST_ASSERT_EQUAL(SCREEN_KEEP, normalTick(sc, 3000, true, false).action);
}

// Ночное «посмотреть на часы»: панель держится подсветку и гаснет сама,
// с отметкой для журнала
void test_screen_peek_holds_then_expires() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, false, false);
    TEST_ASSERT_EQUAL(SCREEN_REFUSED_NONE, sc.requestOn(1000, true, false, true, 30000));
    TEST_ASSERT_TRUE(sc.peeking());

    ScreenStep st = ecoTick(sc, 20000, false, true);
    TEST_ASSERT_EQUAL(SCREEN_KEEP, st.action);
    TEST_ASSERT_FALSE(st.peekExpired);

    st = ecoTick(sc, 31000, false, true);
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, st.action);
    TEST_ASSERT_TRUE(st.peekExpired);
    TEST_ASSERT_FALSE(sc.peeking());
}

// Подсветка перебивает только расписание: на исходе банки панель гаснет
// и посреди неё, иначе полминуты OLED роняли бы устройство в brownout
void test_screen_peek_does_not_beat_battery() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, false, false);
    sc.requestOn(1000, true, false, true, 30000);
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, ecoTick(sc, 2000, false, true, false).action);
}

// Ночной просмотр — это не «хочу экран утром»: подсветка истекла, и утро
// эконома остаётся тёмным, как после любой ночи
void test_screen_eco_night_peek_leaves_morning_dark() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, false, false);                    // ночь, панель тёмная
    sc.requestOn(2000, true, false, true, 30000);
    ecoTick(sc, 3000, false, true);                     // идёт подсветка
    ecoTick(sc, 40000, false, true);                    // истекла, погасили
    TEST_ASSERT_EQUAL(SCREEN_KEEP, ecoTick(sc, 50000, true, false).action);
}

// Час стал рабочим — отсчёт подсветки снимается, иначе дашборд обещал бы
// гашение экрана, которое не случится
void test_screen_window_open_clears_peek() {
    ScreenSchedule sc;
    ecoTick(sc, 1000, false, false);
    sc.requestOn(1000, true, false, true, 30000);
    ecoTick(sc, 2000, true, true);
    TEST_ASSERT_FALSE(sc.peeking());
    TEST_ASSERT_EQUAL_UINT32(0, sc.peekLeftS(2000));
}

// Рубеж по заряду командой не обходится, и начатую подсветку отказ снимает
void test_screen_request_refused_on_battery() {
    ScreenSchedule sc;
    sc.requestOn(1000, true, false, true, 30000);
    TEST_ASSERT_EQUAL(SCREEN_REFUSED_BATTERY, sc.requestOn(2000, false, false, true, 30000));
    TEST_ASSERT_FALSE(sc.peeking());
}

// Яркость в нуле — отказ со своей причиной, а не молчаливый подъём уровня
void test_screen_request_refused_at_zero_brightness() {
    ScreenSchedule sc;
    TEST_ASSERT_EQUAL(SCREEN_REFUSED_BRIGHTNESS, sc.requestOn(1000, true, true, true, 30000));
    TEST_ASSERT_FALSE(sc.peeking());
}

// Днём «включить» — просто включить: гасить по таймеру незачем
void test_screen_request_by_day_starts_no_peek() {
    ScreenSchedule sc;
    TEST_ASSERT_EQUAL(SCREEN_REFUSED_NONE, sc.requestOn(1000, true, false, false, 30000));
    TEST_ASSERT_FALSE(sc.peeking());
}

// Обратный отсчёт — вверх до целых секунд: «0 с» при горящей панели
// читалось бы как сбой
void test_screen_peek_left_rounds_up() {
    ScreenSchedule sc;
    sc.requestOn(1000, true, false, true, 30000);
    TEST_ASSERT_EQUAL_UINT32(30, sc.peekLeftS(1000));
    TEST_ASSERT_EQUAL_UINT32(30, sc.peekLeftS(1001));
    TEST_ASSERT_EQUAL_UINT32(1,  sc.peekLeftS(30999));
    TEST_ASSERT_EQUAL_UINT32(0,  sc.peekLeftS(31000));
}

// Подсветка, начатая за секунды до переполнения millis() (49-й день),
// не должна ни погаснуть сразу, ни гореть вечно
void test_screen_peek_survives_millis_overflow() {
    ScreenSchedule sc;
    const uint32_t t0 = 0xFFFFF000UL;
    ecoTick(sc, t0, false, false);
    sc.requestOn(t0, true, false, true, 30000);
    TEST_ASSERT_EQUAL(SCREEN_KEEP, ecoTick(sc, t0 + 10000UL, false, true).action);
    TEST_ASSERT_EQUAL(SCREEN_TURN_OFF, ecoTick(sc, t0 + 31000UL, false, true).action);
}

// Конец подсветки, выпавший ровно на 0, не должен читаться как «подсветки нет»
void test_screen_peek_end_never_zero() {
    ScreenSchedule sc;
    sc.requestOn(0UL - 30000UL, true, false, true, 30000);
    TEST_ASSERT_TRUE(sc.peeking());
}

// ─── Таймеры цикла ────────────────────────────────────────
// Удержание: действуем, только когда условие продержалось весь срок
void test_hold_needs_full_duration() {
    HoldTimer h;
    TEST_ASSERT_EQUAL(HoldTimer::STARTED, h.step(true, 1000,  30000));
    TEST_ASSERT_EQUAL(HoldTimer::NONE,    h.step(true, 20000, 30000));
    TEST_ASSERT_EQUAL(HoldTimer::ELAPSED, h.step(true, 31000, 30000));
}

// Пропало посреди срока — отсчёт заново, а не с того же места: одиночный
// выброс АЦП не должен копиться к чужому нулю
void test_hold_resets_when_condition_drops() {
    HoldTimer h;
    h.step(true, 1000, 30000);
    TEST_ASSERT_EQUAL(HoldTimer::NONE,    h.step(false, 20000, 30000));
    TEST_ASSERT_EQUAL(HoldTimer::STARTED, h.step(true,  25000, 30000));
    TEST_ASSERT_EQUAL(HoldTimer::NONE,    h.step(true,  50000, 30000));
    TEST_ASSERT_EQUAL(HoldTimer::ELAPSED, h.step(true,  55000, 30000));
}

// После срабатывания отсчёт идёт заново: reconnect() повторяется раз в срок,
// пока связь не вернётся, а не на каждой проверке подряд
void test_hold_repeats_after_elapsed() {
    HoldTimer h;
    h.step(true, 1000, 15000);
    TEST_ASSERT_EQUAL(HoldTimer::ELAPSED, h.step(true, 16000, 15000));
    TEST_ASSERT_EQUAL(HoldTimer::NONE,    h.step(true, 26000, 15000));
    TEST_ASSERT_EQUAL(HoldTimer::ELAPSED, h.step(true, 31000, 15000));
}

// millis() == 0 на старте — это тоже момент начала, а не «не держится»
void test_hold_start_at_zero_millis() {
    HoldTimer h;
    TEST_ASSERT_EQUAL(HoldTimer::STARTED, h.step(true, 0,  100));
    TEST_ASSERT_EQUAL(HoldTimer::NONE,    h.step(true, 50, 100));
}

void test_hold_survives_millis_overflow() {
    HoldTimer h;
    const uint32_t t0 = 0xFFFFF000UL;
    h.step(true, t0, 30000);
    TEST_ASSERT_EQUAL(HoldTimer::NONE,    h.step(true, t0 + 20000UL, 30000));
    TEST_ASSERT_EQUAL(HoldTimer::ELAPSED, h.step(true, t0 + 30000UL, 30000));
}

// Без часов замер идёт по millis(), как раньше: иначе датчик молчал бы
// до первой синхронизации
void test_sensor_clock_without_time_uses_interval() {
    SensorClock c;
    TEST_ASSERT_FALSE(c.due(1000,   -1, 60000));
    TEST_ASSERT_TRUE (c.due(60000,  -1, 60000));
    TEST_ASSERT_FALSE(c.due(61000,  -1, 60000));
    TEST_ASSERT_TRUE (c.due(120000, -1, 60000));
}

// Время только что появилось — не мерим посреди минуты, ждём следующую:
// иначе в историю лёг бы дубль секунды спустя после замера по millis()
void test_sensor_clock_first_minute_waits() {
    SensorClock c;
    TEST_ASSERT_FALSE(c.due(1000, 5, 60000));
    TEST_ASSERT_FALSE(c.due(2000, 5, 60000));
    TEST_ASSERT_TRUE (c.due(3000, 6, 60000));
}

// Одна минута — один замер, сколько бы оборотов цикла на неё ни пришлось
void test_sensor_clock_once_per_minute() {
    SensorClock c;
    c.due(1000, 5, 60000);
    TEST_ASSERT_TRUE (c.due(2000, 6, 60000));
    TEST_ASSERT_FALSE(c.due(2250, 6, 60000));
    TEST_ASSERT_FALSE(c.due(59000, 6, 60000));
}

// В экономе — чётные минуты: момент замера не зависит от того, когда
// часы включили
void test_sensor_clock_eco_takes_even_minutes() {
    SensorClock c;
    c.due(1000, 3, 120000);
    TEST_ASSERT_TRUE (c.due(2000, 4, 120000));
    TEST_ASSERT_FALSE(c.due(3000, 5, 120000));
    TEST_ASSERT_TRUE (c.due(4000, 6, 120000));
}

// Интервал короче минуты не превращается в деление на ноль
void test_sensor_clock_short_interval_is_every_minute() {
    SensorClock c;
    c.due(1000, 7, 30000);
    TEST_ASSERT_TRUE(c.due(2000, 8, 30000));
    TEST_ASSERT_TRUE(c.due(3000, 9, 30000));
}

// Смена часа: 59 → 0 — новая минута, и она чётная
void test_sensor_clock_hour_wrap() {
    SensorClock c;
    c.due(1000, 57, 120000);
    TEST_ASSERT_TRUE (c.due(2000, 58, 120000));
    TEST_ASSERT_FALSE(c.due(3000, 59, 120000));
    TEST_ASSERT_TRUE (c.due(4000, 0,  120000));
}

// Пауза до смены секунды — с запасом в миллисекунду, чтобы проснуться уже
// после границы
void test_loop_pause_wakes_after_second_boundary() {
    TEST_ASSERT_EQUAL_UINT32(101, loopIdlePauseMs(900, 250));
    TEST_ASSERT_EQUAL_UINT32(2,   loopIdlePauseMs(999, 250));
}

// Но не дольше потолка: между секундами цикл набирает отсчёты АЦП
void test_loop_pause_capped() {
    TEST_ASSERT_EQUAL_UINT32(250, loopIdlePauseMs(0,   250));
    TEST_ASSERT_EQUAL_UINT32(250, loopIdlePauseMs(750, 250));
    TEST_ASSERT_EQUAL_UINT32(250, loopIdlePauseMs(751, 250));
}

// Ноль — это не пауза, а спин на полной частоте
void test_loop_pause_never_zero() {
    TEST_ASSERT_EQUAL_UINT32(1, loopIdlePauseMs(500, 0));
}

// Миллисекунды вне секунды (кривой вызов) не дают паузы длиннее секунды
void test_loop_pause_clamps_garbage() {
    TEST_ASSERT_EQUAL_UINT32(2, loopIdlePauseMs(5000, 2000));
}

// ─── Метео: производные ───────────────────────────────────
void test_pressure_mmhg() {
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 760.0f, pressureToMmHg(1013.25f));
}

// На нулевой высоте QNH равен измеренному давлению
void test_qnh_at_sea_level() {
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1000.0f, pressureToQnh(1000.0f, 15.0f, 0.0f));
}

// Выше над уровнем моря → приведённое давление больше измеренного
void test_qnh_above_sea_level() {
    TEST_ASSERT_TRUE(pressureToQnh(1000.0f, 15.0f, 100.0f) > 1000.0f);
}

// Стандартная атмосфера: 1013.25 гПа при 15 °C → 1.225 кг/м³
void test_air_density_standard() {
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.225f, airDensityOf(1013.25f, 15.0f));
}

void test_weather_plausible_ok() {
    TEST_ASSERT_TRUE(weatherPlausible(20.0f, 1013.0f));
    TEST_ASSERT_TRUE(weatherPlausible(-40.0f, 300.0f));
}

void test_weather_plausible_rejects_garbage() {
    TEST_ASSERT_FALSE(weatherPlausible(20.0f, 250.0f));
    TEST_ASSERT_FALSE(weatherPlausible(20.0f, 1300.0f));
    TEST_ASSERT_FALSE(weatherPlausible(NAN, 1013.0f));
    TEST_ASSERT_FALSE(weatherPlausible(20.0f, NAN));
}

// ─── Метео: история давления и тренд ──────────────────────
void test_history_empty_trend() {
    PressureHistory h;
    TEST_ASSERT_EQUAL_UINT8(0, h.count);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, h.trendPerHour());
}

// Одна точка — тренд считать не из чего
void test_history_single_point() {
    PressureHistory h;
    TEST_ASSERT_TRUE(h.maybePush(1013.0f, 0, 300000));
    TEST_ASSERT_EQUAL_UINT8(1, h.count);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, h.trendPerHour());
}

// Первая точка пишется всегда, следующая — только по истечении интервала
void test_history_respects_interval() {
    PressureHistory h;
    TEST_ASSERT_TRUE(h.maybePush(1013.0f, 1000, 300000));
    TEST_ASSERT_FALSE(h.maybePush(1014.0f, 100000, 300000));
    TEST_ASSERT_EQUAL_UINT8(1, h.count);
    TEST_ASSERT_TRUE(h.maybePush(1014.0f, 301000, 300000));
    TEST_ASSERT_EQUAL_UINT8(2, h.count);
}

void test_history_trend_rising() {
    PressureHistory h;
    h.maybePush(1000.0f, 0, 300000);
    h.maybePush(1001.0f, 3600000, 300000);   // +1 гПа за час
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, h.trendPerHour());
}

void test_history_trend_falling() {
    PressureHistory h;
    h.maybePush(1002.0f, 0, 300000);
    h.maybePush(1000.0f, 1800000, 300000);   // -2 гПа за полчаса → -4 гПа/ч
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -4.0f, h.trendPerHour());
}

// Слишком короткая база (< 1 с) — деление дало бы абсурдный наклон
void test_history_trend_needs_time_base() {
    PressureHistory h;
    h.maybePush(1000.0f, 0, 0);
    h.maybePush(1005.0f, 500, 0);
    TEST_ASSERT_EQUAL_UINT8(2, h.count);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, h.trendPerHour());
}

// Переполнение кольца: окно должно съезжать целиком, а самая старая
// точка — попадать в расчёт (был off-by-one, терявший её).
void test_history_wraps_full_window() {
    PressureHistory h;
    // Ступенька ровно на границе окна: давление прыгает после 3-й точки.
    // Линейный рост тут не годится — при сдвиге окна на единицу наклон
    // остался бы прежним, и off-by-one прошёл бы незамеченным.
    for (int i = 0; i < 15; i++)
        h.maybePush(i <= 3 ? 1000.0f : 1010.0f, (uint32_t)i * 60000, 0);   // раз в минуту

    TEST_ASSERT_EQUAL_UINT8(PRESSURE_HISTORY_SIZE, h.count);
    // Окно — точки i=3..14: +10 гПа за 11 минут ≈ 54.55 гПа/ч.
    // Потеря самой старой точки дала бы ровный 0.
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 54.55f, h.trendPerHour());
}

// ─── История показаний для графиков ───────────────────────
void test_trendlog_empty() {
    TrendHistory h;
    TEST_ASSERT_EQUAL_UINT16(0, h.size());
}

// Порядок обхода: at(0) — самая старая точка, at(size()-1) — свежая
void test_trendlog_keeps_order() {
    TrendHistory h;
    for (int i = 0; i < 3; i++)
        h.push((uint32_t)i * 60000, true, 20.0f + i, 1000.0f + i, 0.5f);

    TEST_ASSERT_EQUAL_UINT16(3, h.size());
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 20.0f, h.at(0).temp);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 22.0f, h.at(2).temp);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1002.0f, h.at(2).press);
}

// Переполнение кольца: остаётся хвост, а не голова
void test_trendlog_wraps_to_newest() {
    TrendHistory h;
    const int extra = 5;
    for (int i = 0; i < TREND_HISTORY_SIZE + extra; i++)
        h.push((uint32_t)i * 60000, true, (float)i, 1000.0f, 0.0f);

    TEST_ASSERT_EQUAL_UINT16(TREND_HISTORY_SIZE, h.size());
    TEST_ASSERT_FLOAT_WITHIN(0.001f, (float)extra, h.at(0).temp);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, (float)(TREND_HISTORY_SIZE + extra - 1),
                             h.at(h.size() - 1).temp);
}

// Молчащий датчик — дырка в графике, а не ноль и не прошлое значение:
// нулевая температура среди двадцати градусов испортила бы и линию, и масштаб
void test_trendlog_invalid_is_nan() {
    TrendHistory h;
    h.push(0, true, 21.0f, 1013.0f, 0.4f);
    h.push(60000, false, 21.0f, 1013.0f, 0.4f);

    TEST_ASSERT_FALSE(isnan(h.at(0).temp));
    TEST_ASSERT_TRUE(isnan(h.at(1).temp));
    TEST_ASSERT_TRUE(isnan(h.at(1).press));
    TEST_ASSERT_TRUE(isnan(h.at(1).trend));
}

void test_trendlog_age_seconds() {
    TrendHistory h;
    h.push(1000, true, 21.0f, 1013.0f, 0.0f);
    h.push(61000, true, 21.0f, 1013.0f, 0.0f);

    TEST_ASSERT_EQUAL_UINT32(120, h.ageS(0, 121000));
    TEST_ASSERT_EQUAL_UINT32(60,  h.ageS(1, 121000));
}

// millis() переполняется раз в 49 суток. Возраст считается беззнаковой
// разностью и переживает это; храни мы абсолютное время — график в этот
// момент прыгнул бы на полвека вперёд.
void test_trendlog_age_survives_millis_overflow() {
    TrendHistory h;
    h.push(0xFFFFFF00UL, true, 21.0f, 1013.0f, 0.0f);
    TEST_ASSERT_EQUAL_UINT32(60, h.ageS(0, 0xFFFFFF00UL + 60000UL));
}

void test_trendlog_clear() {
    TrendHistory h;
    h.push(0, true, 21.0f, 1013.0f, 0.0f);
    h.clear();
    TEST_ASSERT_EQUAL_UINT16(0, h.size());
}

// ─── Метео: прогноз ───────────────────────────────────────
void test_forecast_needs_history() {
    TEST_ASSERT_EQUAL_UINT8(0, forecastFromTrend(1.0f, 2));
}

void test_forecast_clear()    { TEST_ASSERT_EQUAL_UINT8(1, forecastFromTrend( 1.0f, 3)); }
void test_forecast_variable() { TEST_ASSERT_EQUAL_UINT8(2, forecastFromTrend( 0.0f, 12)); }
void test_forecast_rain()     { TEST_ASSERT_EQUAL_UINT8(3, forecastFromTrend(-1.0f, 5)); }

void test_forecast_boundaries() {
    TEST_ASSERT_EQUAL_UINT8(2, forecastFromTrend( 0.5f, 3));   // строго больше
    TEST_ASSERT_EQUAL_UINT8(2, forecastFromTrend(-0.5f, 3));   // строго меньше
    TEST_ASSERT_EQUAL_UINT8(1, forecastFromTrend( 0.51f, 3));
    TEST_ASSERT_EQUAL_UINT8(3, forecastFromTrend(-0.51f, 3));
}

// ─── Origin изменяющих запросов ───────────────────────────
static const char* IP = "192.168.1.42";

void test_origin_own_ip() {
    TEST_ASSERT_TRUE(originIsLocalDevice("http://192.168.1.42", IP));
}

// Браузер порт по умолчанию не пишет, но явный :80 — тот же самый origin
void test_origin_explicit_port_80() {
    TEST_ASSERT_TRUE(originIsLocalDevice("http://192.168.1.42:80", IP));
}

// Доступ только по IP: имена, в том числе прежний clock.local, — чужие
void test_origin_rejects_names() {
    TEST_ASSERT_FALSE(originIsLocalDevice("http://clock.local", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("http://clock", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("http://clock.lan", IP));
}

void test_origin_foreign_site() {
    TEST_ASSERT_FALSE(originIsLocalDevice("http://evil.com", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("https://evil.com", IP));
}

// Хост сравнивается целиком — ни префиксом, ни суффиксом
void test_origin_rejects_suffix_trick() {
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.42.evil.com", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.4", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.420", IP));
}

// Соседнее устройство в той же сети — тоже чужой origin
void test_origin_rejects_neighbour_ip() {
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.43", IP));
}

// Устройство отдаёт только http, https с тем же адресом — не наш дашборд
void test_origin_rejects_https_own_ip() {
    TEST_ASSERT_FALSE(originIsLocalDevice("https://192.168.1.42", IP));
}

// "null" шлёт песочница iframe и file://
void test_origin_rejects_null_literal() {
    TEST_ASSERT_FALSE(originIsLocalDevice("null", IP));
}

void test_origin_rejects_empty_and_garbage() {
    TEST_ASSERT_FALSE(originIsLocalDevice("", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice(nullptr, IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("http://", IP));
    TEST_ASSERT_FALSE(originIsLocalDevice("192.168.1.42", IP));
}

// Другой порт — по правилам origin это другой источник
void test_origin_rejects_other_port() {
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.42:8080", IP));
}

// Адреса ещё нет — своих нет вовсе
void test_origin_without_known_ip() {
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.42", ""));
    TEST_ASSERT_FALSE(originIsLocalDevice("http://192.168.1.42", nullptr));
}

void test_origin_rejects_overlong_host() {
    char origin[200];
    snprintf(origin, sizeof(origin), "http://%0*d", 150, 0);
    TEST_ASSERT_FALSE(originIsLocalDevice(origin, IP));
}

// ─── Обновление по Wi-Fi: что принимать ───────────────────
// Начало настоящего firmware.bin: заголовок образа, заголовок сегмента и
// описатель приложения. Проверяемые байты заданы числами из формата, а не
// константами прошивки, — иначе тест повторял бы её ошибку.
static void otaAppHead(uint8_t (&h)[OTA_HEAD_BYTES]) {
    memset(h, 0, sizeof(h));
    h[0]  = 0xE9;                                              // образ ESP
    h[12] = 0x0D;                                              // ESP32-C6
    h[32] = 0x32; h[33] = 0x54; h[34] = 0xCD; h[35] = 0xAB;    // esp_app_desc_t
}

void test_ota_accepts_app_image() {
    uint8_t h[OTA_HEAD_BYTES];
    otaAppHead(h);
    TEST_ASSERT_TRUE(otaImageLooksRight(h, sizeof(h)));
}

// firmware.factory.bin лежит рядом с firmware.bin и начинается с загрузчика —
// целого образа для того же чипа. Записанный в слот, он прошёл бы проверку
// суммы, и часы запускали бы загрузчик вместо прошивки
void test_ota_rejects_factory_image() {
    uint8_t h[OTA_HEAD_BYTES];
    otaAppHead(h);
    h[32] = 0x50; h[33] = 0; h[34] = 0; h[35] = 0;             // описатель загрузчика
    TEST_ASSERT_FALSE(otaImageLooksRight(h, sizeof(h)));
}

// Прошивка от другой платы: ESP32-C3 — тоже RISC-V и тоже 0xE9 в начале
void test_ota_rejects_other_chip() {
    uint8_t h[OTA_HEAD_BYTES];
    otaAppHead(h);
    h[12] = 0x05;
    TEST_ASSERT_FALSE(otaImageLooksRight(h, sizeof(h)));
    h[12] = 0x0D;
    h[13] = 0x01;                                              // старший байт тоже в счёт
    TEST_ASSERT_FALSE(otaImageLooksRight(h, sizeof(h)));
}

void test_ota_rejects_not_an_image() {
    uint8_t h[OTA_HEAD_BYTES];
    otaAppHead(h);
    h[0] = '<';
    TEST_ASSERT_FALSE(otaImageLooksRight(h, sizeof(h)));
}

// Файл короче заголовка: читать за его концом нельзя
void test_ota_rejects_short_file() {
    uint8_t h[OTA_HEAD_BYTES];
    otaAppHead(h);
    TEST_ASSERT_FALSE(otaImageLooksRight(h, sizeof(h) - 1));
    TEST_ASSERT_FALSE(otaImageLooksRight(h, 0));
}

void test_ota_password_must_match_exactly() {
    TEST_ASSERT_TRUE(otaPasswordOk("clock-2026", "clock-2026"));
    TEST_ASSERT_FALSE(otaPasswordOk("clock-2026", "clock-2027"));
    TEST_ASSERT_FALSE(otaPasswordOk("clock-2026", "clock-202"));
    TEST_ASSERT_FALSE(otaPasswordOk("clock-2026", "clock-20266"));
    TEST_ASSERT_FALSE(otaPasswordOk("clock-2026", "Clock-2026"));
    TEST_ASSERT_FALSE(otaPasswordOk("clock-2026", ""));
    TEST_ASSERT_FALSE(otaPasswordOk("clock-2026", nullptr));
}

// Пароль не задан — обновление выключено, а не открыто всем: пустая строка в
// запросе к нему не подходит
void test_ota_empty_password_disables_update() {
    TEST_ASSERT_FALSE(otaPasswordOk("", ""));
    TEST_ASSERT_FALSE(otaPasswordOk("", "clock-2026"));
    TEST_ASSERT_FALSE(otaPasswordOk(nullptr, ""));
}

void test_ota_battery_threshold() {
    TEST_ASSERT_FALSE(otaBatteryOk(0,  true, 20));
    TEST_ASSERT_FALSE(otaBatteryOk(19, true, 20));
    TEST_ASSERT_TRUE(otaBatteryOk(20,  true, 20));
    TEST_ASSERT_TRUE(otaBatteryOk(100, true, 20));
}

// Банки нет — питание от USB, и ноль процентов ничего не значит
void test_ota_without_battery_allowed() {
    TEST_ASSERT_TRUE(otaBatteryOk(0, false, 20));
}

// ─── JSON ─────────────────────────────────────────────────
void test_json_contains_time_key() {
    const char* json = "{\"time\":\"12:00:00\",\"date\":\"10 MAY 2026\"}";
    TEST_ASSERT_TRUE(jsonContainsKey(json, "\"time\""));
}

void test_json_contains_date_key() {
    const char* json = "{\"time\":\"12:00:00\",\"date\":\"10 MAY 2026\"}";
    TEST_ASSERT_TRUE(jsonContainsKey(json, "\"date\""));
}

void test_json_missing_key() {
    const char* json = "{\"time\":\"12:00:00\"}";
    TEST_ASSERT_FALSE(jsonContainsKey(json, "\"cpu\""));
}

// ─── jsonEscape: SSID и прочие чужие строки в снимке ─────
void test_json_escape_plain_passthrough() {
    char out[32];
    TEST_ASSERT_TRUE(jsonEscape("SkyNet 5G", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("SkyNet 5G", out);
}

// Ради этого функция и появилась: кавычка в имени сети рвала весь снимок.
void test_json_escape_quote_and_backslash() {
    char out[32];
    TEST_ASSERT_TRUE(jsonEscape("a\"b\\c", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("a\\\"b\\\\c", out);
}

void test_json_escape_control_chars() {
    char out[32];
    TEST_ASSERT_TRUE(jsonEscape("x\ty\x01", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("x\\u0009y\\u0001", out);
}

// UTF-8 в JSON допустим и идёт как есть: кириллический SSID не должен
// превращаться в кашу из \u-последовательностей по байтам.
void test_json_escape_utf8_untouched() {
    char out[32];
    TEST_ASSERT_TRUE(jsonEscape("Сеть", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("Сеть", out);
}

// Не влезло — false, и обрезано по целой последовательности: половина
// «\"» в выводе оставила бы висящий слеш, который съест закрывающую кавычку.
void test_json_escape_overflow_cuts_whole_sequence() {
    char out[4];
    TEST_ASSERT_FALSE(jsonEscape("ab\"c", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ab", out);
}

// Граница: строка плюс завершающий ноль ровно в буфер — это ещё успех.
void test_json_escape_exact_fit() {
    char out[4];
    TEST_ASSERT_TRUE(jsonEscape("abc", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("abc", out);
}

// Худший случай из web_api.cpp: 32 управляющих символа по 6 байт — буфер
// 32 * 6 + 1 обязан вместить SSID любой длины.
void test_json_escape_worst_case_ssid_fits() {
    char in[33];
    memset(in, 0x01, 32);
    in[32] = '\0';
    char out[32 * 6 + 1];
    TEST_ASSERT_TRUE(jsonEscape(in, out, sizeof(out)));
    TEST_ASSERT_EQUAL_size_t(32 * 6, strlen(out));
}

// ─── Runner ───────────────────────────────────────────────

// ─── AHT20: разбор ответа ─────────────────────────────────
// Кадры посчитаны независимо от прошивки (скриптом, по формулам даташита):
// 25 °C / 50 % RH → raw T = 0x60000, raw H = 0x80000; −10 °C / 80 % RH.
static const uint8_t AHT_FRAME_25C_50RH[AHT20_FRAME_LEN] =
    {0x1C, 0x80, 0x00, 0x06, 0x00, 0x00, 0x4E};
static const uint8_t AHT_FRAME_M10C_80RH[AHT20_FRAME_LEN] =
    {0x1C, 0xCC, 0xCC, 0xC3, 0x33, 0x33, 0xEC};

void test_aht20_crc_reference_vector() {
    // Проверочный вектор CRC-8 Sensirion (поли 0x31, старт 0xFF)
    const uint8_t v[2] = {0xBE, 0xEF};
    TEST_ASSERT_EQUAL_HEX8(0x92, aht20Crc8(v, 2));
}

void test_aht20_decode_room() {
    Aht20Reading r{};
    TEST_ASSERT_EQUAL((int)Aht20Result::Ok, (int)aht20Decode(AHT_FRAME_25C_50RH, r));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, r.tempC);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 50.0f, r.humidityPct);
}

void test_aht20_decode_negative_temp() {
    Aht20Reading r{};
    TEST_ASSERT_EQUAL((int)Aht20Result::Ok, (int)aht20Decode(AHT_FRAME_M10C_80RH, r));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -10.0f, r.tempC);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 80.0f, r.humidityPct);
}

void test_aht20_busy_wins_over_everything() {
    // Бит занятости — раньше CRC: у занятого датчика данные ещё прошлые
    uint8_t f[AHT20_FRAME_LEN];
    memcpy(f, AHT_FRAME_25C_50RH, sizeof(f));
    f[0] = 0x9C;
    f[6] = 0x00;   // и CRC неверный
    Aht20Reading r{-99.0f, -99.0f};
    TEST_ASSERT_EQUAL((int)Aht20Result::Busy, (int)aht20Decode(f, r));
    TEST_ASSERT_EQUAL_FLOAT(-99.0f, r.tempC);   // out не тронут
}

void test_aht20_bad_crc_rejected() {
    uint8_t f[AHT20_FRAME_LEN];
    memcpy(f, AHT_FRAME_25C_50RH, sizeof(f));
    f[2] ^= 0x01;   // одиночный сбитый бит на шине
    Aht20Reading r{-99.0f, -99.0f};
    TEST_ASSERT_EQUAL((int)Aht20Result::BadCrc, (int)aht20Decode(f, r));
    TEST_ASSERT_EQUAL_FLOAT(-99.0f, r.humidityPct);
}

void test_aht20_not_calibrated() {
    uint8_t f[AHT20_FRAME_LEN] = {0x10, 0x80, 0x00, 0x06, 0x00, 0x00, 0};
    f[6] = aht20Crc8(f, 6);   // CRC верный, калибровки нет
    Aht20Reading r{};
    TEST_ASSERT_EQUAL((int)Aht20Result::NotCalibrated, (int)aht20Decode(f, r));
}

void test_aht20_implausible_temp() {
    // raw T = 0xFFFFF → +150 °C: вне паспорта, при верной CRC
    uint8_t f[AHT20_FRAME_LEN] = {0x1C, 0x80, 0x00, 0x0F, 0xFF, 0xFF, 0};
    f[6] = aht20Crc8(f, 6);
    Aht20Reading r{};
    TEST_ASSERT_EQUAL((int)Aht20Result::Implausible, (int)aht20Decode(f, r));
}

void test_aht20_humidity_stays_in_range() {
    // Крайние сырые значения не выводят влажность за 0…100 %
    uint8_t f[AHT20_FRAME_LEN] = {0x1C, 0xFF, 0xFF, 0xF6, 0x00, 0x00, 0};
    f[6] = aht20Crc8(f, 6);
    Aht20Reading r{};
    TEST_ASSERT_EQUAL((int)Aht20Result::Ok, (int)aht20Decode(f, r));
    TEST_ASSERT_TRUE(r.humidityPct <= 100.0f && r.humidityPct > 99.9f);
    uint8_t z[AHT20_FRAME_LEN] = {0x1C, 0x00, 0x00, 0x06, 0x00, 0x00, 0};
    z[6] = aht20Crc8(z, 6);
    TEST_ASSERT_EQUAL((int)Aht20Result::Ok, (int)aht20Decode(z, r));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, r.humidityPct);
}

// ─── Замер AHT20 в два шага ───────────────────────────────
// Читать не раньше, чем пройдут 80 мс после команды
void test_aht20_measure_waits_before_read() {
    Aht20Measure m;
    TEST_ASSERT_FALSE(m.readDue(0));          // без команды читать нечего
    m.begin(1000, 80, 4);
    TEST_ASSERT_FALSE(m.readDue(1000));
    TEST_ASSERT_FALSE(m.readDue(1079));
    TEST_ASSERT_EQUAL_UINT32(30, m.msLeft(1050));
    TEST_ASSERT_TRUE(m.readDue(1080));
    TEST_ASSERT_EQUAL_UINT32(0, m.msLeft(1200));
    m.finish();
    TEST_ASSERT_FALSE(m.readDue(2000));
    TEST_ASSERT_EQUAL_UINT32(0, m.msLeft(2000));
}

// «Занят» откладывает чтение, но не дольше заданного числа повторов
void test_aht20_measure_busy_retries_are_bounded() {
    Aht20Measure m;
    m.begin(0, 80, 2);
    TEST_ASSERT_TRUE(m.onBusy(80, 10));
    TEST_ASSERT_FALSE(m.readDue(89));
    TEST_ASSERT_TRUE(m.readDue(90));
    TEST_ASSERT_TRUE(m.onBusy(90, 10));
    TEST_ASSERT_FALSE(m.onBusy(100, 10));     // попытки кончились
    TEST_ASSERT_FALSE(m.active);
    TEST_ASSERT_FALSE(m.readDue(1000));
}

// Ожидание переживает переполнение millis()
void test_aht20_measure_survives_millis_wrap() {
    Aht20Measure m;
    m.begin(0xFFFFFFF0UL, 80, 4);
    TEST_ASSERT_FALSE(m.readDue(0xFFFFFFFFUL));
    TEST_ASSERT_FALSE(m.readDue(0x0000003FUL));   // прошло 79 мс
    TEST_ASSERT_TRUE(m.readDue(0x00000040UL));    // прошло 80 мс
}

// ─── Влажность при сдвиге температуры ─────────────────────
void test_saturation_vapor_known_points() {
    // Таблицы Магнуса/Бака: 20 °C → 23.4 гПа, 0 °C → 6.11 гПа
    TEST_ASSERT_FLOAT_WITHIN(0.3f, 23.4f, saturationVaporHPa(20.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 6.11f, saturationVaporHPa(0.0f));
}

void test_humidity_unchanged_without_offset() {
    TEST_ASSERT_EQUAL_FLOAT(45.0f, humidityAtTemp(45.0f, 23.0f, 23.0f));
}

void test_humidity_rises_when_air_is_cooler_than_sensor() {
    // Датчик нагрет панелью до 23.0, воздух 22.2: пара столько же, насыщение
    // ниже — значит, относительная влажность воздуха выше показанной.
    float rh = humidityAtTemp(45.0f, 23.0f, 22.2f);
    TEST_ASSERT_TRUE(rh > 45.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 46.8f, rh);
}

void test_humidity_correction_is_reversible() {
    float there = humidityAtTemp(40.0f, 25.0f, 22.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 40.0f, humidityAtTemp(there, 22.0f, 25.0f));
}

void test_humidity_correction_clamped_to_100() {
    TEST_ASSERT_EQUAL_FLOAT(100.0f, humidityAtTemp(95.0f, 25.0f, 15.0f));
}

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    UNITY_BEGIN();

    RUN_TEST(test_uptime_seconds_only);
    RUN_TEST(test_uptime_minutes);
    RUN_TEST(test_uptime_hours);
    RUN_TEST(test_uptime_days);
    RUN_TEST(test_uptime_large);

    RUN_TEST(test_brightness_night_22);
    RUN_TEST(test_brightness_night_3);
    RUN_TEST(test_brightness_morning);
    RUN_TEST(test_brightness_day);
    RUN_TEST(test_brightness_evening);
    RUN_TEST(test_brightness_levels_keep_pre_gamma_output);
    RUN_TEST(test_min_visible_level_is_actually_visible);
    RUN_TEST(test_brightness_no_time_is_not_full_scale);
    RUN_TEST(test_brightness_boundary_6);
    RUN_TEST(test_brightness_boundary_8);
    RUN_TEST(test_brightness_boundary_20);
    RUN_TEST(test_brightness_pct_full);
    RUN_TEST(test_brightness_pct_night);
    RUN_TEST(test_brightness_pct_zero);
    RUN_TEST(test_pct_zero_stays_off);
    RUN_TEST(test_pct_contrast_roundtrip_is_stable);

    RUN_TEST(test_format_time_normal);
    RUN_TEST(test_format_time_midnight);
    RUN_TEST(test_format_time_max);

    RUN_TEST(test_format_date);
    RUN_TEST(test_format_date_single_digit_day);

    RUN_TEST(test_rssi_excellent);
    RUN_TEST(test_rssi_good);
    RUN_TEST(test_rssi_fair);
    RUN_TEST(test_rssi_poor);
    RUN_TEST(test_rssi_boundary_50);
    RUN_TEST(test_rssi_boundary_51);

    RUN_TEST(test_stopwatch_zero);
    RUN_TEST(test_stopwatch_milliseconds);
    RUN_TEST(test_stopwatch_minutes);
    RUN_TEST(test_stopwatch_before_hour);
    RUN_TEST(test_stopwatch_exactly_hour);
    RUN_TEST(test_stopwatch_hours);
    RUN_TEST(test_stopwatch_many_hours);
    RUN_TEST(test_stopwatch_split_layout);

    RUN_TEST(test_sw_starts_idle);
    RUN_TEST(test_sw_runs_from_start_moment);
    RUN_TEST(test_sw_restart_is_noop);
    RUN_TEST(test_sw_pause_freezes);
    RUN_TEST(test_sw_pause_when_not_running);
    RUN_TEST(test_sw_resume_accumulates);
    RUN_TEST(test_sw_reset_clears);
    RUN_TEST(test_sw_reset_while_running);
    RUN_TEST(test_sw_survives_millis_overflow);
    RUN_TEST(test_sw_gen_survives_pause_resume);
    RUN_TEST(test_sw_gen_unchanged_on_restart_noop);
    RUN_TEST(test_sw_gen_changes_on_new_run);
    RUN_TEST(test_sw_gen_is_unique_per_run);
    RUN_TEST(test_sw_state_codes_are_stable);

    RUN_TEST(test_battery_full);
    RUN_TEST(test_battery_above_full);
    RUN_TEST(test_battery_empty);
    RUN_TEST(test_battery_below_empty);
    RUN_TEST(test_battery_curve_point);
    RUN_TEST(test_battery_curve_zero_protects_the_cell);
    RUN_TEST(test_battery_tail_is_not_steeper_than_adc_noise);
    RUN_TEST(test_battery_interpolation);
    RUN_TEST(test_battery_thresholds_land_where_intended);
    RUN_TEST(test_battery_monotonic);
    RUN_TEST(test_battery_mah_scale_is_usable_capacity);
    RUN_TEST(test_battery_mah_clamps_above_full);
    RUN_TEST(test_battery_plausible_usb);
    RUN_TEST(test_battery_plausible_battery);
    RUN_TEST(test_battery_plausible_full_with_calibration);
    RUN_TEST(test_battery_percent_saturates_above_curve);

    RUN_TEST(test_battery_median_odd);
    RUN_TEST(test_battery_median_even);
    RUN_TEST(test_battery_median_sorts_in_place);
    RUN_TEST(test_battery_median_empty);
    RUN_TEST(test_battery_median_ignores_minority_dips);
    RUN_TEST(test_battery_smooth_pulls_toward_fresh);
    RUN_TEST(test_battery_smooth_zero_alpha_holds);
    RUN_TEST(test_battery_smooth_suppresses_single_spike);
    RUN_TEST(test_battery_jump_detects_usb_unplug);
    RUN_TEST(test_battery_jump_ignores_noise);

    RUN_TEST(test_drive_full_scale);
    RUN_TEST(test_drive_bottom_step_is_far_below_contrast_floor);
    RUN_TEST(test_drive_is_monotonic);
    RUN_TEST(test_drive_midpoint_is_gamma_corrected);
    RUN_TEST(test_drive_registers_in_range);

    RUN_TEST(test_batt_warn_steady_above_blink_threshold);
    RUN_TEST(test_batt_warn_blinks_at_and_below_threshold);
    RUN_TEST(test_batt_warn_blink_duty_is_half);
    RUN_TEST(test_batt_warn_blink_alternates_every_second);

    RUN_TEST(test_power_profile_names);
    RUN_TEST(test_power_profile_tightens_with_level);
    RUN_TEST(test_power_profile_auto_on_only_in_normal);
    RUN_TEST(test_power_profile_bad_index_is_normal);
    RUN_TEST(test_window_plain);
    RUN_TEST(test_window_over_midnight);
    RUN_TEST(test_window_whole_day);
    RUN_TEST(test_power_screen_follows_window);
    RUN_TEST(test_power_screen_off_on_critical_charge);
    RUN_TEST(test_power_screen_on_above_critical);
    RUN_TEST(test_power_screen_ignores_critical_without_battery);
    RUN_TEST(test_power_screen_battery_gate_needs_no_hour);
    RUN_TEST(test_power_screen_critical_and_schedule_combine);
    RUN_TEST(test_power_stopwatch_beats_choice);
    RUN_TEST(test_power_choice_restored_after_stopwatch);
    RUN_TEST(test_power_hold_happens_only_under_stopwatch);
    RUN_TEST(test_power_stopwatch_lifts_schedule_not_brightness);
    RUN_TEST(test_power_screen_on_at_night_while_stopwatch_runs);
    RUN_TEST(test_power_screen_off_at_night_on_stopwatch_pause);
    RUN_TEST(test_power_sleeps_at_zero);
    RUN_TEST(test_power_never_sleeps_without_battery);
    RUN_TEST(test_power_wake_threshold_has_margin);
    RUN_TEST(test_power_wakes_when_battery_gone);
    RUN_TEST(test_power_sleep_and_wake_do_not_overlap);
    RUN_TEST(test_power_mode_from_name);
    RUN_TEST(test_power_mode_from_name_rejects_garbage);
    RUN_TEST(test_power_mode_from_name_rejects_removed_survival);

    RUN_TEST(test_screen_window_close_turns_panel_off);
    RUN_TEST(test_screen_no_edge_on_first_step);
    RUN_TEST(test_screen_normal_morning_turns_on_once);
    RUN_TEST(test_screen_normal_manual_off_returns_next_morning);
    RUN_TEST(test_screen_eco_morning_waits_for_button);
    RUN_TEST(test_screen_eco_manual_off_stays_off);
    RUN_TEST(test_screen_battery_return_turns_on_only_in_normal);
    RUN_TEST(test_screen_morning_in_eco_not_replayed_in_normal);
    RUN_TEST(test_screen_peek_holds_then_expires);
    RUN_TEST(test_screen_peek_does_not_beat_battery);
    RUN_TEST(test_screen_eco_night_peek_leaves_morning_dark);
    RUN_TEST(test_screen_window_open_clears_peek);
    RUN_TEST(test_screen_request_refused_on_battery);
    RUN_TEST(test_screen_request_refused_at_zero_brightness);
    RUN_TEST(test_screen_request_by_day_starts_no_peek);
    RUN_TEST(test_screen_peek_left_rounds_up);
    RUN_TEST(test_screen_peek_survives_millis_overflow);
    RUN_TEST(test_screen_peek_end_never_zero);

    RUN_TEST(test_hold_needs_full_duration);
    RUN_TEST(test_hold_resets_when_condition_drops);
    RUN_TEST(test_hold_repeats_after_elapsed);
    RUN_TEST(test_hold_start_at_zero_millis);
    RUN_TEST(test_hold_survives_millis_overflow);
    RUN_TEST(test_sensor_clock_without_time_uses_interval);
    RUN_TEST(test_sensor_clock_first_minute_waits);
    RUN_TEST(test_sensor_clock_once_per_minute);
    RUN_TEST(test_sensor_clock_eco_takes_even_minutes);
    RUN_TEST(test_sensor_clock_short_interval_is_every_minute);
    RUN_TEST(test_sensor_clock_hour_wrap);
    RUN_TEST(test_loop_pause_wakes_after_second_boundary);
    RUN_TEST(test_loop_pause_capped);
    RUN_TEST(test_loop_pause_never_zero);
    RUN_TEST(test_loop_pause_clamps_garbage);

    RUN_TEST(test_pressure_mmhg);
    RUN_TEST(test_qnh_at_sea_level);
    RUN_TEST(test_qnh_above_sea_level);
    RUN_TEST(test_air_density_standard);
    RUN_TEST(test_weather_plausible_ok);
    RUN_TEST(test_weather_plausible_rejects_garbage);

    RUN_TEST(test_history_empty_trend);
    RUN_TEST(test_history_single_point);
    RUN_TEST(test_history_respects_interval);
    RUN_TEST(test_history_trend_rising);
    RUN_TEST(test_history_trend_falling);
    RUN_TEST(test_history_trend_needs_time_base);
    RUN_TEST(test_history_wraps_full_window);

    RUN_TEST(test_trendlog_empty);
    RUN_TEST(test_trendlog_keeps_order);
    RUN_TEST(test_trendlog_wraps_to_newest);
    RUN_TEST(test_trendlog_invalid_is_nan);
    RUN_TEST(test_trendlog_age_seconds);
    RUN_TEST(test_trendlog_age_survives_millis_overflow);
    RUN_TEST(test_trendlog_clear);

    RUN_TEST(test_forecast_needs_history);
    RUN_TEST(test_forecast_clear);
    RUN_TEST(test_forecast_variable);
    RUN_TEST(test_forecast_rain);
    RUN_TEST(test_forecast_boundaries);

    RUN_TEST(test_origin_own_ip);
    RUN_TEST(test_origin_explicit_port_80);
    RUN_TEST(test_origin_rejects_names);
    RUN_TEST(test_origin_foreign_site);
    RUN_TEST(test_origin_rejects_suffix_trick);
    RUN_TEST(test_origin_rejects_neighbour_ip);
    RUN_TEST(test_origin_rejects_https_own_ip);
    RUN_TEST(test_origin_rejects_null_literal);
    RUN_TEST(test_origin_rejects_empty_and_garbage);
    RUN_TEST(test_origin_rejects_other_port);
    RUN_TEST(test_origin_without_known_ip);
    RUN_TEST(test_origin_rejects_overlong_host);

    RUN_TEST(test_ota_accepts_app_image);
    RUN_TEST(test_ota_rejects_factory_image);
    RUN_TEST(test_ota_rejects_other_chip);
    RUN_TEST(test_ota_rejects_not_an_image);
    RUN_TEST(test_ota_rejects_short_file);
    RUN_TEST(test_ota_password_must_match_exactly);
    RUN_TEST(test_ota_empty_password_disables_update);
    RUN_TEST(test_ota_battery_threshold);
    RUN_TEST(test_ota_without_battery_allowed);

    RUN_TEST(test_json_contains_time_key);
    RUN_TEST(test_json_contains_date_key);
    RUN_TEST(test_json_missing_key);
    RUN_TEST(test_json_escape_plain_passthrough);
    RUN_TEST(test_json_escape_quote_and_backslash);
    RUN_TEST(test_json_escape_control_chars);
    RUN_TEST(test_json_escape_utf8_untouched);
    RUN_TEST(test_json_escape_overflow_cuts_whole_sequence);
    RUN_TEST(test_json_escape_exact_fit);
    RUN_TEST(test_json_escape_worst_case_ssid_fits);

    RUN_TEST(test_aht20_crc_reference_vector);
    RUN_TEST(test_aht20_decode_room);
    RUN_TEST(test_aht20_decode_negative_temp);
    RUN_TEST(test_aht20_busy_wins_over_everything);
    RUN_TEST(test_aht20_bad_crc_rejected);
    RUN_TEST(test_aht20_not_calibrated);
    RUN_TEST(test_aht20_implausible_temp);
    RUN_TEST(test_aht20_humidity_stays_in_range);
    RUN_TEST(test_aht20_measure_waits_before_read);
    RUN_TEST(test_aht20_measure_busy_retries_are_bounded);
    RUN_TEST(test_aht20_measure_survives_millis_wrap);
    RUN_TEST(test_saturation_vapor_known_points);
    RUN_TEST(test_humidity_unchanged_without_offset);
    RUN_TEST(test_humidity_rises_when_air_is_cooler_than_sensor);
    RUN_TEST(test_humidity_correction_is_reversible);
    RUN_TEST(test_humidity_correction_clamped_to_100);
    return UNITY_END();
}
