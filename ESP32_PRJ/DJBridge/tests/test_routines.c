#include "routines.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
    plan p;
    char out[79];
    assert(!parse_plan("", &p));
    assert(!parse_plan("013001", &p));
    assert(parse_plan("0130018114007F0401", &p));
    encode_plan(&p, out);
    assert(strcmp(out, "0130018114007F0401") == 0 && plan_enabled(&p));
    assert(!parse_plan("0130018114007F0801", &p));
    assert(!parse_plan("0130028114007F04018114007F8401", &p));
    scheduler s = {.cfg = p};
    trigger(&s, 1900, 0, 0, 1000);
    assert(dequeue_action(&s, 1000) < 0);
    trigger(&s, 2100, 0, 0, 2000);
    trigger(&s, 2000, 0, 0, 3000);
    assert(dequeue_action(&s, 3100) == 0);
    trigger(&s, 1800, 0, 0, 4000);
    assert(dequeue_action(&s, 4100) < 0);
    trigger(&s, 2100, 0, 0, 5000);
    trigger(&s, 1800, 0, 0, 6000);
    assert(dequeue_action(&s, 6100) < 0);
    trigger(&s, 2400, 0, 0, 38000);
    trigger(&s, 1600, 0, 0, 74000);
    assert(dequeue_action(&s, 74000) < 0);
    s = (scheduler){.cfg = {1, 48, 1, {{128, 1, 0, 8, 4, 1}}}};
    clock_tick(&s, 0, 0);
    clock_tick(&s, 61000, 60000);
    assert(dequeue_action(&s, 61000) < 0);
    clock_tick(&s, 100000, 604800000);
    clock_tick(&s, 160000, 604860000);
    assert(dequeue_action(&s, 160001) == 0);
    clock_tick(&s, 161000, 604861000);
    assert(dequeue_action(&s, 161001) < 0);
    s = (scheduler){.cfg = {1, 48, 2, {{131, 100, 0, 127, 4, 1}, {133, 120, 0, 127, 132, 1}}}};
    trigger(&s, 100, 130, 150, 1000);
    trigger(&s, 100, 99, 99, 2000);
    assert(dequeue_action(&s, 2001) < 0);
    puts("PASS rules: validity, time, weekday, no stale/cold start, no repeats, conflicts and "
         "cooldown");
    return 0;
}
