#include "boardlog.h"
#include <assert.h>
#include <string.h>
int main(void) {
    board_ring r = {0};
    board_snapshot s = {0};
    char row[96];
    for (unsigned i = 1; i <= 103; i++)
        board_add(&r, 4294967296ULL + i, BL_RUN, i, 132);
    board_begin(&s, &r, 4294967500ULL, 7, 100);
    for (unsigned i = 0; i < 100; i++)
        board_add(&r, 4999999999ULL, BL_OK, 10, 1);
    assert(board_next(&s, 7, row) && !strcmp(row, "DLOG 100 BEGIN 96 4294967500"));
    for (unsigned i = 1; i <= 96; i++) {
        char expected[96];
        snprintf(expected, sizeof expected, "DLOG 100 %u %llu 10 %u 132", i, 4294967303ULL + i,
                 i + 7);
        assert(board_next(&s, 7, row) && !strcmp(row, expected));
    }
    assert(board_next(&s, 7, row) && !strcmp(row, "DLOG 100 END"));
    assert(!board_next(&s, 7, row));
    board_begin(&s, &r, 5000000000ULL, 7, 200);
    assert(!board_next(&s, 0, row) && !s.active);
    board_begin(&s, &r, 5000000000ULL, 7, 201);
    assert(!board_next(&s, 8, row) && !board_next(&s, 7, row));
    puts("PASS board export: 96 entries, wrap during snapshot, >49 days uptime, disconnect and "
         "owner change");
}
