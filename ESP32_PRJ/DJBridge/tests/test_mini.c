/* Synthetic inputs only. Run with a host C compiler, not on the power station. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "mini.h"

static void scan_cases(void) {
    uint8_t ad[] = {2,1,6, 5,0xff,0xaa,0x08,0x98,0x10};
    assert(mini_adv(ad, sizeof ad) == MINI_MODEL);
    for (size_t n=0; n < sizeof ad; ++n) assert(mini_adv(ad,n) == MINI_OTHER);
    ad[7]=0x97;
    assert(mini_adv(ad,sizeof ad) == MINI_OTHER);
    ad[7]=0x98; ad[6]=0xff;
    assert(mini_adv(ad,sizeof ad) == MINI_OTHER);
    const uint8_t hint[] = "\x10\x09" "Power1000Mini-X";
    assert(mini_adv(hint,sizeof hint-1) == MINI_NAME_ONLY);
    const uint8_t conflict[] = {5,0xff,0xaa,8,0x98,0,5,0xff,0xaa,8,0x91,0};
    assert(mini_adv(conflict,sizeof conflict) == MINI_OTHER);
    assert(mini_valid_address("0A:BC:19:e0:23:FF"));
    assert(!mini_valid_address("AA:BB:cc:09:00:GG"));
    assert(!mini_valid_address("AA-BB-CC-DD-EE-FF"));
    assert(!mini_valid_address(""));
}

static void telemetry_cases(void) {
    uint8_t data[] = {
        0,0,16,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
        0x20,0x30,9,0, 0x26,0x1d, 95,0,2,0,0,0,0,
        0x30,0x30,4,0, 0x2c,1, 0x90,1
    };
    mini_report_t r;
    assert(mini_report61(data,sizeof data,&r));
    assert(r.has_battery && r.has_power);
    assert(r.soc_x100 == 7462 && r.minutes==95 && r.time_type==2);
    assert(r.input_w==400 && r.output_w==300);
    printf("Synthetic SOC %.2f%%, input %u W, output %u W, time %u min\n",
           r.soc_x100/100.0, r.input_w, r.output_w, r.minutes);
    for (size_t n=0; n<sizeof data; ++n) {
        bool valid=mini_report61(data,n,&r);
        if (n==29) assert(valid && r.has_battery && !r.has_power);
        else assert(!valid && !r.has_battery && !r.has_power);
    }
    data[16]=0x79; /* unknown tag, power only */
    assert(mini_report61(data,sizeof data,&r) && !r.has_battery && r.has_power);
    data[16]=0x30; /* duplicate power tag */
    assert(!mini_report61(data,sizeof data,&r));
    data[16]=0x20; data[20]=0xff; data[21]=0xff;
    assert(!mini_report61(data,sizeof data,&r));
    data[18]=0xff; data[19]=0xff;
    assert(!mini_report61(data,sizeof data,&r));
    data[2]=0;
    assert(!mini_report61(data,sizeof data,&r));
    assert(!mini_report61(NULL,0,&r));
}
int main(void) {
    scan_cases();
    telemetry_cases();
    puts("PASS: synthetic advertisement, address, telemetry and invalid-input cases.");
    return 0;
}
