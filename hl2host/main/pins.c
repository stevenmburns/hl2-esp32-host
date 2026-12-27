#include "pins.h"

#include <stddef.h>

static int forbidden(int gpio)
{
    return (gpio >= 22 && gpio <= 37) || gpio == 43 || gpio == 44 || gpio == 45 || gpio > 48;
}

int pins_check(const pin_use_t *uses, int n, void (*report)(const pin_use_t *a, const pin_use_t *b))
{
    int problems = 0;
    for (int i = 0; i < n; i++) {
        if (uses[i].gpio < 0) {
            continue;
        }
        if (forbidden(uses[i].gpio)) {
            problems++;
            if (report) {
                report(&uses[i], NULL);
            }
        }
        for (int j = i + 1; j < n; j++) {
            if (uses[j].gpio == uses[i].gpio) {
                problems++;
                if (report) {
                    report(&uses[i], &uses[j]);
                }
            }
        }
    }
    return problems;
}
