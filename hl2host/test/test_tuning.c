#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "../main/pins.h"
#include "../main/tuning.h"

static int failures;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            failures++;                                                  \
        }                                                                \
    } while (0)

static tuning_t at(uint32_t hz, uint32_t step_hz)
{
    tuning_t t;
    tuning_init(&t, hz, 0);
    while (tuning_step_hz(&t) != step_hz) {
        tuning_next_step(&t);
    }
    return t;
}

static void test_turn(void)
{
    tuning_t t = at(14200000, 1000);
    CHECK(tuning_turn(&t, 1) && t.freq_hz == 14201000);
    CHECK(tuning_turn(&t, -3) && t.freq_hz == 14198000);
    CHECK(!tuning_turn(&t, 0) && t.freq_hz == 14198000);

    // Off-grid snaps to the grid in the direction of travel.
    t = at(14200050, 1000);
    CHECK(tuning_turn(&t, 1) && t.freq_hz == 14201000);
    t = at(14200050, 1000);
    CHECK(tuning_turn(&t, -1) && t.freq_hz == 14200000);
    t = at(14200050, 1000);
    CHECK(tuning_turn(&t, 2) && t.freq_hz == 14202000);
    t = at(14200050, 1000);
    CHECK(tuning_turn(&t, -2) && t.freq_hz == 14199000);

    // Band edges clamp, and a turn pushing against an edge reports no change.
    t = at(TUNING_MAX_HZ - 50, 100);
    CHECK(tuning_turn(&t, 5) && t.freq_hz == TUNING_MAX_HZ);
    CHECK(!tuning_turn(&t, 1) && t.freq_hz == TUNING_MAX_HZ);
    t = at(TUNING_MIN_HZ + 10, 100000);
    CHECK(tuning_turn(&t, -7) && t.freq_hz == TUNING_MIN_HZ);
    CHECK(!tuning_turn(&t, -1));
    // Large turns do not overflow.
    t = at(TUNING_MIN_HZ, 100000);
    CHECK(tuning_turn(&t, 2000000000) && t.freq_hz == TUNING_MAX_HZ);
    CHECK(tuning_turn(&t, -2000000000) && t.freq_hz == TUNING_MIN_HZ);
}

static void test_init_and_steps(void)
{
    tuning_t t;
    tuning_init(&t, 5, 99);
    CHECK(t.freq_hz == TUNING_MIN_HZ);
    CHECK(tuning_step_hz(&t) == 100);
    tuning_init(&t, 50000000, 0);
    CHECK(t.freq_hz == TUNING_MAX_HZ);
    CHECK(tuning_step_hz(&t) == 10);

    uint32_t prev = 0;
    for (unsigned i = 0; i < tuning_n_steps(); i++) {
        CHECK(tuning_step_hz(&t) > prev);
        prev = tuning_step_hz(&t);
        tuning_next_step(&t);
    }
    CHECK(tuning_step_hz(&t) == 10); // wrapped
    // Changing step does not move the frequency.
    tuning_init(&t, 14200050, 0);
    tuning_next_step(&t);
    CHECK(t.freq_hz == 14200050);
}

static void test_detent(void)
{
    tuning_detent_t d;
    tuning_detent_init(&d, 4, 100);
    CHECK(tuning_detent_update(&d, 100) == 0);
    CHECK(tuning_detent_update(&d, 103) == 0); // partial turn
    CHECK(tuning_detent_update(&d, 104) == 1);
    // Bounce around the rest position produces nothing.
    int bounce[] = {103, 104, 105, 104, 103, 104, 105, 107, 105};
    for (size_t i = 0; i < sizeof(bounce) / sizeof(bounce[0]); i++) {
        CHECK(tuning_detent_update(&d, bounce[i]) == 0);
    }
    CHECK(tuning_detent_update(&d, 116) == 3); // fast spin between polls
    CHECK(tuning_detent_update(&d, 113) == 0);
    CHECK(tuning_detent_update(&d, 112) == -1);
    CHECK(tuning_detent_update(&d, 99) == -3);
    CHECK(tuning_detent_update(&d, 100) == 0);
    CHECK(tuning_detent_update(&d, -8) == -27); // -108 counts
    // Sum of all reported detents equals the net whole detents moved.
    tuning_detent_init(&d, 4, 0);
    int32_t total = 0, count = 0;
    srand(1);
    for (int i = 0; i < 100000; i++) {
        count += rand() % 9 - 4;
        total += tuning_detent_update(&d, count);
        int32_t lag = count - total * 4;
        CHECK(lag > -4 && lag < 4);
    }
    // counts_per_detent of 0 is treated as 1.
    tuning_detent_init(&d, 0, 0);
    CHECK(tuning_detent_update(&d, 3) == 3);
}

// Feed `polls` polls of one raw level; returns the last non-NONE event.
static tuning_btn_event_t hold(tuning_btn_t *b, int level, int polls, int *events)
{
    tuning_btn_event_t last = TUNING_BTN_NONE;
    for (int i = 0; i < polls; i++) {
        tuning_btn_event_t e = tuning_btn_update(b, level);
        if (e != TUNING_BTN_NONE) {
            last = e;
            (*events)++;
        }
    }
    return last;
}

static void test_button(void)
{
    tuning_btn_t b;
    int ev = 0;
    // 5 ms polls, 4 to debounce, 600 ms for a long press.
    tuning_btn_init(&b, 5, 4, 600);
    CHECK(hold(&b, 1, 50, &ev) == TUNING_BTN_NONE && ev == 0);
    CHECK(!tuning_btn_busy(&b)); // released and settled: the encoder task may sleep
    tuning_btn_update(&b, 0);
    CHECK(tuning_btn_busy(&b)); // debouncing a press
    hold(&b, 1, 1, &ev);
    CHECK(!tuning_btn_busy(&b) && ev == 0); // a one-poll blip, rejected
    // Short press: nothing while held, a click on release.
    CHECK(hold(&b, 0, 40, &ev) == TUNING_BTN_NONE && ev == 0);
    CHECK(hold(&b, 1, 10, &ev) == TUNING_BTN_CLICK && ev == 1);
    // Long press: fires once while still held, nothing on release.
    ev = 0;
    CHECK(hold(&b, 0, 115, &ev) == TUNING_BTN_NONE && ev == 0); // 4 debounce + 111 polls < 600 ms
    CHECK(tuning_btn_busy(&b)); // pressed, timing the long press
    CHECK(hold(&b, 0, 10, &ev) == TUNING_BTN_LONG && ev == 1);
    CHECK(!tuning_btn_busy(&b)); // held after the long press: only the release matters
    CHECK(hold(&b, 0, 200, &ev) == TUNING_BTN_NONE && ev == 1);
    CHECK(hold(&b, 1, 10, &ev) == TUNING_BTN_NONE && ev == 1);
    // Bounce shorter than the debounce does nothing.
    ev = 0;
    for (int i = 0; i < 20; i++) {
        hold(&b, 0, 2, &ev);
        hold(&b, 1, 1, &ev);
    }
    CHECK(ev == 0);
}

static void test_modes(void)
{
    CHECK(strcmp(radio_mode_name(RADIO_FT8), "FT8") == 0 && strcmp(radio_mode_name(RADIO_FT4), "FT4") == 0);
    CHECK(radio_dial_count(RADIO_SSB) == 0 && radio_dial_count(RADIO_FT8) == 10 && radio_dial_count(RADIO_FT4) == 8);
    for (radio_mode_t m = RADIO_FT8; m <= RADIO_FT4; m++) {
        for (int i = 1; i < radio_dial_count(m); i++) {
            CHECK(radio_dial_hz(m, i) > radio_dial_hz(m, i - 1));
        }
        for (int i = 0; i < radio_dial_count(m); i++) {
            CHECK(radio_dial_hz(m, i) >= TUNING_MIN_HZ && radio_dial_hz(m, i) <= TUNING_MAX_HZ);
        }
    }
    CHECK(radio_dial_nearest(RADIO_FT8, 14200000) == 5);           // 20 m -> 14.074
    CHECK(radio_dial_hop(RADIO_FT8, 14200000, 0) == 14074000);     // entering FT8 on 20 m
    CHECK(radio_dial_hop(RADIO_FT8, 14074000, 1) == 18100000);
    CHECK(radio_dial_hop(RADIO_FT8, 14074000, -2) == 7074000);
    CHECK(radio_dial_hop(RADIO_FT8, 1840000, -3) == 1840000);      // stops at the ends
    CHECK(radio_dial_hop(RADIO_FT8, 28074000, 5) == 28074000);
    CHECK(radio_dial_hop(RADIO_FT4, 7074000, 0) == 7047500);
    CHECK(radio_dial_hop(RADIO_SSB, 7100000, 3) == 7100000);
}

static void test_bands(void)
{
    CHECK(strcmp(radio_band_name(0), "160m") == 0 && strcmp(radio_band_name(RADIO_N_BANDS - 1), "10m") == 0);
    CHECK(radio_band_of(14200000) == 4 && radio_band_of(14000000) == 4 && radio_band_of(14350000) == 4);
    CHECK(radio_band_of(14350001) == -1 && radio_band_of(5357000) == -1 && radio_band_of(1799999) == -1);
    band_mem_t m;
    band_mem_init(&m);
    for (int i = 0; i < RADIO_N_BANDS; i++) {
        CHECK(radio_band_of(m.hz[i]) == i); // first-visit frequencies lie in their bands
    }
    CHECK(band_mem_hop(&m, 14200000, 1) == 18130000);
    CHECK(band_mem_hop(&m, 14200000, -2) == 7200000);
    CHECK(band_mem_hop(&m, 14200000, 0) == 14200000);
    CHECK(band_mem_hop(&m, 1900000, -1) == 1900000);   // stops at the ends
    CHECK(band_mem_hop(&m, 28400000, 3) == 28400000);
    // The band remembers where it was left.
    band_mem_note(&m, 7155000);
    band_mem_note(&m, 5357000); // outside the bands: ignored
    CHECK(band_mem_hop(&m, 14200000, -2) == 7155000);
    CHECK(band_mem_hop(&m, 7155000, 0) == 7155000);
    // From outside the bands, the next band in the direction of travel is one step.
    CHECK(band_mem_hop(&m, 5357000, 1) == 7155000);
    CHECK(band_mem_hop(&m, 5357000, -1) == 3800000);
    CHECK(band_mem_hop(&m, 5357000, 2) == 10120000);
    CHECK(band_mem_hop(&m, 5357000, 0) == 5357000);
    CHECK(band_mem_hop(&m, 500000, 1) == 1900000);
    CHECK(band_mem_hop(&m, 500000, -1) == 1900000);
    CHECK(band_mem_hop(&m, 29900000, -1) == 28400000);
    CHECK(band_mem_hop(&m, 29900000, 1) == 28400000);
}

static void test_knob(void)
{
    CHECK(tuning_knob(-20, 1, 2, -60, 0) == -18);
    CHECK(tuning_knob(-20, -3, 2, -60, 0) == -26);
    CHECK(tuning_knob(-2, 5, 2, -60, 0) == 0);
    CHECK(tuning_knob(-58, -5, 2, -60, 0) == -60);
    CHECK(tuning_knob(0, 2000000000, 2, -60, 0) == 0); // no overflow
}

static int reports;
static void count_report(const pin_use_t *a, const pin_use_t *b)
{
    (void)a;
    (void)b;
    reports++;
}

static void test_pins(void)
{
    const pin_use_t ok[] = {{4, "a"}, {5, "b"}, {-1, "unused"}, {-1, "unused too"}, {48, "led"}, {0, "sw"}};
    CHECK(pins_check(ok, 6, count_report) == 0 && reports == 0);
    const pin_use_t dup[] = {{4, "a"}, {6, "sda"}, {5, "b"}, {6, "sw"}, {6, "third"}};
    CHECK(pins_check(dup, 5, count_report) == 3 && reports == 3); // 3 pairs on GPIO 6
    reports = 0;
    const pin_use_t bad[] = {{26, "flash"}, {37, "psram"}, {43, "tx"}, {44, "rx"}, {45, "strap"}, {49, "none"},
                             {22, "none"},  {38, "fine"},  {46, "fine"}, {21, "fine"}};
    CHECK(pins_check(bad, 10, NULL) == 7);
    CHECK(pins_check(bad, 10, count_report) == 7 && reports == 7);
}

int main(void)
{
    test_pins();
    test_bands();
    test_knob();
    test_button();
    test_modes();
    test_turn();
    test_init_and_steps();
    test_detent();
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("tuning: all tests passed\n");
    return 0;
}
