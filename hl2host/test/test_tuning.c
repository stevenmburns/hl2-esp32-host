#include <stdio.h>
#include <stdlib.h>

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

int main(void)
{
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
