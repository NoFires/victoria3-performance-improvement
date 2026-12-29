// Lists addresses of direct B/BL instructions to one target: xref FILE TEXT_OFFSET TEXT_SIZE BASE TARGET
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
int main(int c, char** v) {
    if (c != 6) return 2;
    const uint64_t off = strtoull(v[2], 0, 0), size = strtoull(v[3], 0, 0), base = strtoull(v[4], 0, 0), to = strtoull(v[5], 0, 0);
    const int fd = open(v[1], O_RDONLY);
    const char* map = mmap(0, off + size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) return 1;
    const uint32_t* w = (const uint32_t*)(map + off);
    for (uint64_t i = 0; i < size / 4; ++i)
        if ((w[i] & 0x7c000000) == 0x14000000 && base + i * 4 + (int64_t)((int32_t)(w[i] << 6) >> 6) * 4 == to)
            printf("%llx\n", (unsigned long long)(base + i * 4));
}
