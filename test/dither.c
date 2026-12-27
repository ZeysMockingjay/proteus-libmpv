#include "test_utils.h"
#include "video/out/dither.h"

#define MAX_SIZE (1 << 8)

int main(void)
{
    static float made[MAX_SIZE * MAX_SIZE], computed[MAX_SIZE * MAX_SIZE];

    for (int sizeb = 2; sizeb <= 7; sizeb++) {
        int count = 1 << (2 * sizeb);
        mp_make_fruit_dither_matrix(made, sizeb);
        mp_compute_fruit_dither_matrix(computed, sizeb);
        assert_memcmp(made, computed, count * sizeof(made[0]));
    }
}
