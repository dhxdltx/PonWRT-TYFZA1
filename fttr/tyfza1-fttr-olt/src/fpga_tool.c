
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

struct fpga_mdio_req { uint32_t addr; uint32_t data; };
#define FPGA_IOC_READ  _IOWR('F', 1, struct fpga_mdio_req)
#define FPGA_IOC_WRITE _IOW('F', 2, struct fpga_mdio_req)

static uint32_t r(int fd, uint32_t a) { struct fpga_mdio_req q = {a, 0}; ioctl(fd, FPGA_IOC_READ, &q); return q.data; }
static void w(int fd, uint32_t a, uint32_t v) { struct fpga_mdio_req q = {a, v}; ioctl(fd, FPGA_IOC_WRITE, &q); }

int main(int argc, char **argv) {
    int fd = open("/dev/fpga_mdio", O_RDWR);
    if (fd < 0) { perror("/dev/fpga_mdio"); return 1; }
    if (argc >= 3 && argv[1][0] == 'r') {
        uint32_t a = strtoul(argv[2], NULL, 0);
        printf("0x%08x = 0x%08x\n", a, r(fd, a));
        return 0;
    }
    if (argc >= 4 && argv[1][0] == 'w') {
        uint32_t a = strtoul(argv[2], NULL, 0);
        uint32_t v = strtoul(argv[3], NULL, 0);
        w(fd, a, v);
        printf("W 0x%08x = 0x%08x\n", a, v);
        return 0;
    }
    uint32_t addrs[] = {
        0x0, 0x10, 0x11, 0x20, 0x10001,
        0x20480, 0x20880, 0x30000, 0x30001, 0x30002, 0x30003, 0x30004, 0x30005,
        0x30086, 0x30089, 0x300ca, 0x300da,
        0x40004, 0x40006, 0x40010, 0x40011, 0x40024, 0x40028, 0x40029, 0x40042,
        0x40080, 0x40084, 0x40085, 0x400f0,
        0x40400, 0x40401, 0x40402, 0x40403,
        0x40800, 0x40801, 0x40802, 0x40803,
        0x41000, 0x41001, 0x41002, 0x41004, 0x41005, 0x41006
    };
    for (size_t i = 0; i < sizeof(addrs)/sizeof(addrs[0]); i++) {
        printf("0x%06x = 0x%08x\n", addrs[i], r(fd, addrs[i]));
    }
    close(fd);
    return 0;
}
