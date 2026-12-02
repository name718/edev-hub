#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "edev_common.h"

EDEV_STATIC_ASSERT(EDEV_IS_POW2(EDEV_CACHELINE_SIZE), "cacheline must be 64 bytes");

int main(void)
{
    int arr[7] = {0};
    assert(EDEV_ARRAY_SIZE(arr) == 7);

    assert(EDEV_IS_POW2(0) == 0);
    assert(EDEV_IS_POW2(1) == 1);
    assert(EDEV_IS_POW2(3) == 0);
    assert(EDEV_IS_POW2(16) == 1);

    assert(EDEV_ALIGN_UP(13, 8) == 16);
    assert(EDEV_ALIGN_UP(16, 8) == 16);
    assert(EDEV_ALIGN_UP(0x100000005ULL, 8u) == 0x100000008ULL);

    assert(strcmp(edev_strerror(EDEV_OK), "OK") == 0);
    assert(strcmp(edev_strerror(EDEV_ERR_INVAL), "INVALID_ARG") == 0);
    assert(strcmp(edev_strerror(-999), "UNKNOWN") == 0);

    printf("test_smoke passed!\n");
    return 0;
}
