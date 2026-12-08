#include "display.h"
#include "config.h"
#include "app.h"
#include "clock_utils.h"
#include "display_calc.h"
#include <U8g2lib.h>
#include <SPI.h>
#include <time.h>

// ============================================================
//  display.cpp — всё, что знает про геометрию экрана.
// ============================================================

static U8G2_SSD1322_NHD_256X64_F_4W_HW_SPI
    u8g2(U8G2_R0, OLED_CS_PIN, OLED_DC_PIN, OLED_RST_PIN);

static bool        displayOn        = true;   // питание: /api/power и расписание
// Уровень шкалы интерфейса, 0..255. В регистры тока панели он переводится
// в refreshPanel() — там же объяснено, почему это не одно и то же.
//
// Стартуем не с максимума: до первого applyAutoBrightness() успевают пройти
// заставка и вся инициализация, а на батарее это самый дорогой режим панели.
// Уровень тот же, что автоматика берёт при неизвестном часе (brightnessNoTime).
static uint8_t     currentLevel     = CONTRAST_EVENING;
static bool        manualBrightness = false;
static const char* brightnessLabel  = "No time";

// Питание панели и яркость связаны (см. refreshPanel), поэтому обе функции
// нужны раньше, чем идут их разделы.
static void refreshPanel();
static void applyLevel(uint8_t val, const char* label);

// Раскладка часов: поля слева/справа и место под знак градуса.
static const int CLOCK_MARGIN  = 4;
static const int DEGREE_W      = 9;    // кружок градуса после цифр
static const int SEP_GAP       = 8;    // воздух вокруг разделителя
static const int TEMP_BASELINE = 42;   // выше часов: шрифт мельче, иначе висит низко

// Два яруса левого поля — когда есть влажность. Цифры часов (logisoso46,
// база 50) занимают строки 4..49, и ярусы вписаны ровно в них:
// температура — строки 4..24, зазор 4, влажность — 29..49. Верх и низ
// левого поля совпадают с верхом и низом часов, поэтому экран не выглядит
// перекошенным.
//
// Оба яруса одним шрифтом, logisoso20 (цифры у него 21 строку, не 20).
// Первый вариант был 26 над 16: влажность читалась как подпись к
// температуре, а не как равноправное показание. Шрифт 22 дал бы зазор
// в 2 строки — два числа сливались бы в один блок; 18 — зазор 10, но
// цифры заметно мельче, чем позволяет поле.
static const int TEMP2_BASELINE = 25;
static const int HUM_BASELINE   = 50;  // вровень с базой часов
static const int DROP_W         = 9;   // капелька: диск r=4 + острие над ним
static const int DROP_GAP       = 3;   // от капельки до цифр

// Геометрия поля ".mmm" последнего полного кадра; < 0 — нужен полный кадр.
static int  swMsX = 0, swMsBoxX = -1, swMsBoxW = 0;
// Текст последнего полного кадра целиком. До часа по нему сверяются первые
// пять символов "MM:SS", от часа — вся строка "HH:MM:SS": там миллисекунд нет,
// и полный кадр нужен раз в секунду, а не на каждый вызов.
static char swLastFull[16] = "";

#if HAS_DISPLAY
// Снимок последнего отправленного кадра. На циферблате секунд нет: HH:MM,
// температура и нижняя строка меняются раз в минуту, а полный кадр уходил в
// панель каждую секунду — 8 КБ по SPI плюс распаковка 1 бит → 4 бита на
// каждый тайл. Сравнение буфера стоит микросекунды и снимает почти всю эту
// работу; заметно это станет после перехода на light sleep, где процессор
// начнёт спать между кадрами.
//
// Сравниваем сам буфер, а не «ключ» из полей раскладки: ключ пришлось бы
// дополнять при каждой правке кадра, а цена забытого поля — замерший экран,
// который ничем себя не выдаёт.
static uint8_t lastFrame[2048];        // 256×64 бит — ровно буфер u8g2 (_F_)
static bool    lastFrameValid = false; // false — что лежит в панели, мы не знаем

static size_t frameBytes() {
    return (size_t)u8g2.getBufferTileWidth() * u8g2.getBufferTileHeight() * 8;
}

// Запомнить то, что сейчас в буфере, как содержимое панели.
static void rememberFrame() {
    if (frameBytes() != sizeof(lastFrame)) { lastFrameValid = false; return; }
    memcpy(lastFrame, u8g2.getBufferPtr(), sizeof(lastFrame));
    lastFrameValid = true;
}

static void sendFrameIfChanged() {
    if (lastFrameValid && frameBytes() == sizeof(lastFrame)
        && memcmp(u8g2.getBufferPtr(), lastFrame, sizeof(lastFrame)) == 0)
        return;
    u8g2.sendBuffer();
    rememberFrame();
}
#endif

// ─── Инициализация ────────────────────────────────────────
void displayBegin() {
#if HAS_DISPLAY
    SPI.begin(OLED_CLK_PIN, -1, OLED_DIN_PIN, OLED_CS_PIN);
    u8g2.begin();
    lastFrameValid = false;   // инициализация очистила память панели
    refreshPanel();
#endif
}

void displaySplash(const char* msg) {
#if HAS_DISPLAY
    u8g2.clearBuffer();
    u8g2.setFont(u8g2_font_6x10_tr);
    u8g2.drawStr(50, 35, msg);
    sendFrameIfChanged();
#else
    (void)msg;
#endif
}

// ─── Питание ──────────────────────────────────────────────
// Панель светится, только когда её не выключили И контраст ненулевой.
// Регистр контраста SSD1322 (0xC1) задаёт ток сегментов, а не яркость до
// нуля: на нулевом значении панель не гаснет, а продолжает заметно светить.
// Поэтому «0 %» доводится до конца через power save — иначе ползунок в
// нижнем положении не выключал бы экран, а лишь слегка притушивал.
static bool panelLit() { return displayOn && currentLevel > 0; }

static void refreshPanel() {
#if HAS_DISPLAY
    if (!panelLit()) { u8g2.setPowerSave(1); return; }

    // Ток задают два регистра, а не один (см. display_calc.h). setContrast()
    // из u8g2 пишет только 0xC1, master-регистр шлём сами — иначе нижняя
    // половина шкалы упирается в 1/256 полного тока и экран на ней светит
    // почти так же, как на максимуме.
    PanelDrive d = panelDriveForLevel(currentLevel);
    u8g2.sendF("ca", 0x0C7, d.master);
    u8g2.setContrast(d.contrast);
    u8g2.setPowerSave(0);      // ток выставлен заранее: панель не моргнёт
#endif
}

// Питание панели и только оно. Яркость эта функция не трогает: при нулевом
// уровне панель останется тёмной, и это правильный ответ — ноль ползунка
// пользователь поставил сам, и он значит «выключено».
//
// Раньше здесь стоял молчаливый подъём до CONTRAST_MIN_VISIBLE, чтобы команда
// «включить» давала видимый результат. Видимый она давала, но ценой вранья:
// уровень уезжал с 0 % на 28 %, дашборд об этом не узнавал (ползунок в ручном
// режиме со снимком не сверяется) и продолжал показывать 0 при светящейся
// панели. Теперь отказ виден снаружи — им занимается screenSetPower().
void displaySetPower(bool on) {
    displayOn = on;
#if HAS_DISPLAY
    // Пока панель была тёмной, её могли сбросить (глитч питания, помеха по
    // RST), и сверяться со снимком больше не с чем. Первый кадр после
    // включения шлём целиком, дальше снова по изменению.
    if (on) lastFrameValid = false;
#endif
    refreshPanel();
    Serial.printf("Display -> %s\n", panelLit() ? "ON" : "OFF");
}

// Наружу отдаём фактическое состояние панели, а не флаг питания: расписание
// в main.cpp и дашборд спрашивают «экран сейчас виден?», и при нулевой
// яркости честный ответ — нет.
bool displayIsOn() { return panelLit(); }

// ─── Яркость ──────────────────────────────────────────────
static void applyLevel(uint8_t val, const char* label) {
#if HAS_DISPLAY
    // Подъём с нуля — то же включение, что и displaySetPower(true): ноль держал
    // панель в power save, за это время её могли сбросить, и снимок больше не
    // говорит, что в ней лежит. Без сброса первый кадр после такого подъёма
    // совпал бы со снимком и не ушёл, и на тёмной после сброса панели
    // картинка появилась бы только со сменой минуты.
    if (currentLevel == 0 && val > 0) lastFrameValid = false;
#endif
    currentLevel = val;
    brightnessLabel = label;
    refreshPanel();      // ноль гасит панель, ненулевое — пересчитывает ток
}

void displaySetManualPct(int pct) {
    manualBrightness = true;
    // Ползунок в нуле — это «выключить», а не «еле светит»: гашение делает
    // refreshPanel(), здесь остаётся назвать уровень своим именем.
    applyLevel(pctToContrast(pct), pct <= 0 ? "Off" : "Manual");
}

void displaySetAuto() { manualBrightness = false; }

bool displayIsManual() { return manualBrightness; }

// Масштаб авто-яркости: эконом-режимы прижимают всю шкалу разом, а не
// правят таблицу часов — деление на «утро/день/вечер/ночь» остаётся.
static uint8_t autoScalePct = 100;

void displaySetAutoScale(uint8_t pct) {
    if (pct > 100) pct = 100;
    autoScalePct = pct;
}

static void applyAutoLevel(BrightnessLevel b) {
    if (manualBrightness) return;
    // Ниже единицы не опускаемся: ноль гасит панель совсем (см. refreshPanel),
    // а автоматика яркости экран выключать не должна — за это отвечают ночное
    // расписание и порог заряда.
    uint8_t scaled = (uint8_t)((uint32_t)b.contrast * autoScalePct / 100);
    if (scaled == 0) scaled = 1;
    // Метка сверяется наравне с уровнем. Раньше смотрели только на уровень, а
    // после возврата из ручного режима он может совпасть с авто-уровнем часа:
    // 71 % на ползунке — это ровно Evening (181). Тогда applyLevel() не
    // вызывался, и дашборд до смены часа показывал «Manual» при включённом
    // авто. strcmp, а не сравнение указателей: склеивать одинаковые литералы
    // компилятор не обязан.
    if (scaled != currentLevel || strcmp(b.label, brightnessLabel) != 0) {
        applyLevel(scaled, b.label);
        Serial.printf("Auto brightness -> %s (%d)\n", brightnessLabel, currentLevel);
    }
}

void displayAutoForHour(int hour) { applyAutoLevel(brightnessForHour(hour)); }

// Часы не встали: расписание применить не к чему, но яркость выставить надо —
// иначе панель осталась бы на стартовом уровне до самого первого синка.
void displayAutoNoTime() { applyAutoLevel(brightnessNoTime()); }

uint8_t     displayLevel()           { return currentLevel; }
const char* displayBrightnessLabel() { return brightnessLabel; }

void displayInvalidateStopwatch() { swMsBoxX = -1; swLastFull[0] = '\0'; }

// Одна точка округления на экран и дашборд. Раньше дашборд округлял сам, из
// bmp_temp с сотыми, и выходило двойное округление: 25.047 здесь давало 25.0,
// а в снимке 25.05, которое браузер доводил до 25.1. Теперь он показывает
// эту строку как есть (bmp_temp_disp в web_api.cpp).
void displayTempText(char* buf, size_t sz) {
    if (weather.tempValid) snprintf(buf, sz, "%.1f", weather.temperature);
    else               snprintf(buf, sz, "--");
}

// ─── Нижняя строка: погода + батарея ─────────────────────
#if HAS_DISPLAY
// Маленькая иконка батареи: рамка + «носик» + заливка по проценту.
// Рисует левым краем в x, верх иконки yTop (высота 7). Возвращает полную ширину.
static int drawBattIcon(int x, int yTop, uint8_t pct) {
    const int w = 14, h = 7;
    u8g2.drawFrame(x, yTop, w, h);              // контур тела
    u8g2.drawBox(x + w, yTop + 2, 2, 3);        // носик
    int fillW = (int)pct * (w - 2) / 100;       // заливка пропорционально
    if (fillW > 0) u8g2.drawBox(x + 1, yTop + 1, fillW, h - 2);
    return w + 2;                               // тело + носик
}

// Крупная перечёркнутая батарея на месте температуры. Когда заряда почти
// не осталось, это важнее погоды: цифру в углу можно и не заметить, а знак
// во всё левое поле — нет.
//
// Рамка и перечёркивание в две линии: одиночная на 256×64 при низком
// контрасте теряется, особенно под наклоном.
static void drawBattWarn(int xLeft, int avail) {
    // −10 % к прежним 44×24: знак и без того крупнейший объект левого поля,
    // а лишний воздух вокруг него читается лучше, чем лишние пиксели в нём.
    // Носик остался 3: 2.7 округлять некуда, а 2 px — это уже минус треть.
    const int w = 40, h = 22, nub = 3;
    // Перечёркивание выходит за габарит на столько с каждого конца. Пока оно
    // упиралось в рамку изнутри, диагональ читалась как деталь самой батареи
    // (шкала заряда наискось); вылет за контур ни с чем не спутать.
    const int over = 4;
    int x = xLeft + (avail - (w + nub)) / 2;
    int y = TEMP_BASELINE - h;

    u8g2.drawFrame(x, y, w, h);
    u8g2.drawFrame(x + 1, y + 1, w - 2, h - 2);
    u8g2.drawBox(x + w, y + h / 2 - 4, nub, 8);          // носик

    // Из-под левого нижнего угла в правый верхний и дальше наружу, над
    // носиком: диагональ упирается ровно в углы рамки, так что вылет виден
    // с обеих сторон, а носик не съедает верхний конец линии.
    int x0 = x - over,            y0 = y + h - 1 + over;
    int x1 = x + w + nub + over,  y1 = y - over;
    u8g2.drawLine(x0,     y0, x1 - 1, y1);              // перечёркивание
    u8g2.drawLine(x0 + 1, y0, x1,     y1);
}

// Нижний ярус левого поля: капелька и «45%».
//
// Капелька рисуется, а не берётся из шрифта: в наборах _tr её нет, а
// подпись «RH» на 256×64 читалась бы как ещё одно число. Без значка
// «45%» под температурой легко принять за заряд батареи — тот тоже в %.
//
// Блок центрируется по всей ширине поля, а не по avail, как цифры
// температуры: у той справа висит кружок градуса, и её видимый центр как
// раз приходится на середину поля. Центрируй влажность по avail — она
// съехала бы на 4 px влево от температуры.
static void drawHumidity(int xLeft, int fieldW) {
    char hstr[6];
    snprintf(hstr, sizeof(hstr), "%.0f%%", weather.humidity);   // 0..100 — зажато в humidityAtTemp

    u8g2.setFont(u8g2_font_logisoso20_tr);   // тот же, что у температуры над ней
    int hw = u8g2.getStrWidth(hstr);
    int x  = xLeft + (fieldW - (DROP_W + DROP_GAP + hw)) / 2;

    // Диск r=4 стоит на базе (нижняя строка 49 — как у цифр), острие на
    // 11 строк выше центра диска: итого 16 из 21 строки цифр. Значок ниже
    // цифр — чтобы главным в ярусе оставалось число, а не капля.
    int cx = x + DROP_W / 2;
    int cy = HUM_BASELINE - 5;
    u8g2.drawDisc(cx, cy, 4);
    u8g2.drawTriangle(cx, cy - 11, cx - 4, cy, cx + 4, cy);

    u8g2.drawStr(x + DROP_W + DROP_GAP, HUM_BASELINE, hstr);
}

// Фаза мигания знака разряда — общая для крупного знака и иконки в строке
// статуса: если бы они мигали вразнобой, это читалось бы как неисправность
// экрана, а не как тревога. Секунду кадра берём из time(), а не из millis():
// почему именно так — в display_calc.h.
static bool battWarnPhaseOn() {
    return battWarnVisible(battery.percent, (uint32_t)time(nullptr),
                           BATTERY_BLINK_PCT);
}

// Нижняя строка: сегменты через точку слева, батарея справа.
// mark — маркер перед сегментами ("II " на паузе) или nullptr.
//
// Сегменты упорядочены по убыванию важности: если строка не помещается
// до батареи, хвост просто не рисуется. Раньше ширина не проверялась вовсе
// и всё держалось на том, что сегментов заведомо мало.
static void drawBottomStatus(const char* mark, bool withDate, bool withTemp) {
    u8g2.setFont(u8g2_font_5x7_tr);

    char tstr[12], pstr[12];
    const char* segs[5];
    int n = 0;

    if (withDate && timeSynced) {
        segs[n++] = dayShortBuf;
        segs[n++] = dateBuf;
    }
    // Датчики отказывают порознь, и строка говорит про каждый своё: «no
    // sensor» — только когда молчат оба. Без барометра давление остаётся
    // прочерком на своём месте, а не исчезает: пропавший сегмент сдвигал бы
    // строку и читался бы как другая раскладка, а не как отказ.
    if (!weather.valid && !weather.tempValid) {
        segs[n++] = "no sensor";
    } else {
        if (withTemp && weather.tempValid) {
            snprintf(tstr, sizeof(tstr), "%.1fC", weather.temperature);
            segs[n++] = tstr;
        }
        if (weather.valid) snprintf(pstr, sizeof(pstr), "%.0fhPa", weather.pressure);
        else               snprintf(pstr, sizeof(pstr), "--hPa");
        segs[n++] = pstr;
    }
    // Адрес — последним: смотрят на него редко (открыть дашборд, когда роутер
    // выдал новый), поэтому при нехватке места жертвуем именно им. Другого
    // способа узнать IP с самих часов нет — mDNS убран.
    // На секундомере не показываем: там режим сосредоточенный.
    // 0.0.0.0 — сети нет, показывать нечего.
    if (withDate && localIP.length() && localIP != "0.0.0.0") segs[n++] = localIP.c_str();

    // Батарею считаем первой, чтобы знать, где заканчивается место под текст.
    // Показывается, только если обнаружена (иначе питание от USB).
    int textLimit = 254;
    if (battery.valid) {
        char pctStr[6];
        snprintf(pctStr, sizeof(pctStr), "%u%%", battery.percent);
        int pctW   = u8g2.getStrWidth(pctStr);
        int iconW  = 16;                         // 14 тело + 2 носик
        int totalW = iconW + 3 + pctW;
        // Своё имя, а не x: батарея прижата к правому краю независимо
        // от курсора сегментов выше, и путать их не стоит.
        int xBat   = 256 - totalW - 2;
        // Ниже BATTERY_BLINK_PCT иконка мигает вместе с крупным знаком, а
        // проценты рядом остаются на месте: числу мигание только мешает
        // читаться, да и место под него всё равно занято.
        if (battWarnPhaseOn())
            drawBattIcon(xBat, 56, battery.percent);  // верх 56 → низ 62, вровень с текстом
        u8g2.drawStr(xBat + iconW + 3, 63, pctStr);
        textLimit = xBat - 4;                     // воздух между текстом и иконкой
    }

    int x = 2;
    if (mark && mark[0]) {
        u8g2.drawStr(x, 63, mark);
        x += u8g2.getStrWidth(mark);
    }
    for (int i = 0; i < n; i++) {
        int gap = i ? 8 : 0;
        if (x + gap + u8g2.getStrWidth(segs[i]) > textLimit) break;
        if (gap) {
            u8g2.drawBox(x + 3, 59, 2, 2);   // разделитель-точка по центру строки
            x += gap;
        }
        u8g2.drawStr(x, 63, segs[i]);
        x += u8g2.getStrWidth(segs[i]);
    }
}
#endif

// ─── Кадр ─────────────────────────────────────────────────
void displayDraw() {
#if !HAS_DISPLAY
    return;
#else
    if (!panelLit()) return;
    u8g2.clearBuffer();

    if (!stopwatch.idle()) {
        // ── Режим секундомера ──────────────────────────
        char full[16];
        formatStopwatch(stopwatch.elapsed(millis()), full, sizeof(full));  // "MM:SS.mmm"
        // делим на "MM:SS" (крупно) и хвост (мельче): ".mmm" у секундомера
        // до часа, ":SS" после. Точность у %s — чтобы гарантия влезания была
        // видна компилятору, а не держалась на длине формата в formatStopwatch.
        char mmss[6];  char msStr[8];
        memcpy(mmss, full, 5);   mmss[5] = '\0';
        snprintf(msStr, sizeof(msStr), "%.*s", (int)sizeof(msStr) - 1, full + 5);

        u8g2.setFont(u8g2_font_logisoso46_tr);
        int mainW = u8g2.getStrWidth(mmss);
        u8g2.setFont(u8g2_font_logisoso24_tr);
        int msW = u8g2.getStrWidth(msStr);

        int totalW  = mainW + msW + 4;
        int xMain   = (256 - totalW) / 2;
        int xMs     = xMain + mainW + 4;

        u8g2.setFont(u8g2_font_logisoso46_tr);
        u8g2.drawStr(xMain, 50, mmss);
        u8g2.setFont(u8g2_font_logisoso24_tr);
        u8g2.drawStr(xMs, 50, msStr);

        // Геометрия для частичной перерисовки в displayStopwatchFrame()
        swMsX    = xMs;
        swMsBoxX = (xMs / 8) * 8;
        int boxRight = ((xMs + msW + 7) / 8) * 8 + 8;   // +тайл запаса справа
        if (boxRight > 256) boxRight = 256;
        swMsBoxW = boxRight - swMsBoxX;
        snprintf(swLastFull, sizeof(swLastFull), "%s", full);

        u8g2.drawHLine(0, 53, 256);

        // Низ: погода + батарея, с маркером состояния секундомера
        drawBottomStatus(stopwatch.running() ? nullptr : "II ", false, true);

    } else {
        // ── Часы: слева температура, справа HH:MM ──────
        char hh[3] = { timeBuf[0], timeBuf[1], 0 };
        char mm[3] = { timeBuf[3], timeBuf[4], 0 };

        u8g2.setFont(u8g2_font_logisoso46_tr);
        int dw  = u8g2.getStrWidth("00");
        int cw  = u8g2.getStrWidth(":");
        const int gap = 4;
        int clockW = dw * 2 + cw + gap * 2;

        // Разделитель привязан к часам, а не к температуре: иначе дёргался бы
        // при смене её ширины.
        int xClock = 256 - CLOCK_MARGIN - clockW;
        int digitL = xClock + u8g2.getXOffsetGlyph('0');   // левый пиксель «0» и «2»

        int x = xClock;
        u8g2.drawStr(x, 50, hh);  x += dw + gap;
        u8g2.drawStr(x, 50, ":"); x += cw + gap;
        u8g2.drawStr(x, 50, mm);

        // Поле температуры отмеряется от часов, а не от черты: черта ниже
        // сдвинута ради вида, а цифры должны стоять где стояли.
        int leftW = xClock - 2 * SEP_GAP - CLOCK_MARGIN;
        int avail = leftW - DEGREE_W;

        // Без влажности (AHT20 молчит) — прежняя раскладка в один ярус:
        // отказ одного датчика не должен перекраивать экран и оставлять
        // под температурой пустую дыру или «--%». От раскладки зависит и
        // место черты, поэтому решаем здесь, до неё.
        const bool twoTier = weather.humidityValid;

        // Черта — посередине между правым краем показаний и левым краем
        // «0»/«2» часов (столбец 111). Край показаний — кружок ° у «XX.X» от
        // 20° тем шрифтом, которым температура сейчас рисуется:
        //  • один ярус, logisoso32: кружок кончается на 86 → черта на 98,
        //    пустых столбцов 11 и 12 (сумма нечётная, ровнее не выйдет);
        //  • два яруса, logisoso20: кружок кончается на 74, и там же
        //    (на 73) кончается «◊45%» под ним → черта на 92, пустых 17 и 18.
        // Пока черта в двух ярусах стояла на 98, как в одном, слева от неё
        // было 23 пустых столбца против 12 справа — показания висели
        // отдельно от неё, а не делили экран с часами.
        // При 10.0–19.9 кружок на 3px правее (u8g2 включает в ширину строки
        // пустое поле слева у узкой «1») — черта выставлена под обычную
        // комнатную температуру, а не под этот случай.
        u8g2.setFont(twoTier ? u8g2_font_logisoso20_tr : u8g2_font_logisoso32_tr);
        int refW = u8g2.getStrWidth("20.0");
        int degR = CLOCK_MARGIN + (avail - refW) / 2 + refW + 4 + 3;   // центр ° + радиус, как в drawCircle ниже
        int xSep = (degR + digitL) / 2;
        u8g2.drawVLine(xSep, 4, 46);     // разделитель на всю высоту цифр

        if (battery.valid && battery.percent <= BATTERY_CRITICAL_PCT) {
            // Заряд на исходе — вместо погоды предупреждение, а ниже
            // BATTERY_BLINK_PCT ещё и мигающее. Температура в этой фазе не
            // возвращается: поле должно оставаться пустым, иначе мигание
            // выглядело бы как перескок между двумя показаниями.
            if (battWarnPhaseOn()) drawBattWarn(CLOCK_MARGIN, leftW);
        } else {
            // Знак градуса — кружком: в наборе _tr символа ° нет.
            char tstr[8];
            displayTempText(tstr, sizeof(tstr));

            const uint8_t* font      = twoTier ? u8g2_font_logisoso20_tr : u8g2_font_logisoso32_tr;
            const uint8_t* fontSmall = twoTier ? u8g2_font_logisoso18_tr : u8g2_font_logisoso26_tr;
            int base = twoTier ? TEMP2_BASELINE : TEMP_BASELINE;

            int th = twoTier ? 21 : 32;
            u8g2.setFont(font);
            int tw = u8g2.getStrWidth(tstr);
            if (tw > avail && weather.tempValid) {         // "-12.3" шире плюсовой:
                snprintf(tstr, sizeof(tstr), "%.0f", weather.temperature);
                tw = u8g2.getStrWidth(tstr);           // сперва жертвуем десятыми
            }
            if (tw > avail) {                          // и только потом размером
                th = twoTier ? 18 : 26;
                u8g2.setFont(fontSmall);
                tw = u8g2.getStrWidth(tstr);
            }

            int xT = CLOCK_MARGIN + (avail - tw) / 2;
            u8g2.drawStr(xT, base, tstr);
            u8g2.drawCircle(xT + tw + 4, base - th + 4, 3);   // ° у верха цифр

            if (twoTier) drawHumidity(CLOCK_MARGIN, leftW);
        }

        u8g2.drawHLine(0, 53, 256);

        drawBottomStatus(nullptr, true, false);
        swMsBoxX      = -1;            // на часах поля ".mmm" нет,
        swLastFull[0] = '\0';          // и сверять следующий кадр не с чем
    }

    sendFrameIfChanged();
#endif
}

// Полный кадр стоит ~24 мс и 25 fps не выдержит, поэтому между секундами
// шлём только полоску ".mmm" (~2 мс). Полный — когда меняется "MM:SS".
void displayStopwatchFrame() {
#if !HAS_DISPLAY
    return;
#else
    if (!panelLit()) return;

    uint32_t el = stopwatch.elapsed(millis());
    char full[16];
    formatStopwatch(el, full, sizeof(full));

    // От часа формат "HH:MM:SS": миллисекунд в нём нет, дробить нечего — но и
    // гнать полный кадр на каждый вызов незачем. Раньше условие el >= 3600000
    // делало ровно это: значение менялось раз в секунду, а кадр уходил в панель
    // 25 раз, по ~24 мс на SPI каждый.
    if (el >= 3600000UL) {
        if (strcmp(full, swLastFull) != 0) displayDraw();
        return;
    }

    if (swMsBoxX < 0 || memcmp(full, swLastFull, 5) != 0) {
        displayDraw();
        return;
    }

    u8g2.setDrawColor(0);
    u8g2.drawBox(swMsBoxX, 24, swMsBoxW, 27);   // y 24..50, линию на y=53 не трогаем
    u8g2.setDrawColor(1);
    u8g2.setFont(u8g2_font_logisoso24_tr);
    u8g2.drawStr(swMsX, 50, full + 5);
    u8g2.updateDisplayArea(swMsBoxX / 8, 3, swMsBoxW / 8, 4);
    // Полоска уехала в панель — снимок полного кадра обязан это учесть,
    // иначе следующий полный кадр может показаться «таким же» и не уйти.
    if (lastFrameValid) rememberFrame();
#endif
}
