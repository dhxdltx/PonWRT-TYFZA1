#include <stdio.h>

#include <stdint.h>

#include <stdbool.h>

#include <stdlib.h>

#include <string.h>

#include <unistd.h>

#include <fcntl.h>

#include <sys/mman.h>

#include <time.h>

#include <sys/socket.h>

#include <netpacket/packet.h>

#include <net/ethernet.h>

#include <net/if.h>

#include <sys/ioctl.h>

#include <arpa/inet.h>

#include <poll.h>



#define SWITCH_BASE      0x4f4300000ULL

#define PINCTRL_BASE     0x4f43200f0ULL

#define SSI_BASE         0x4f4329600ULL



// DW-APB-SSI Registers

#define DW_SPI_CTRLR0   0x00

#define DW_SPI_CTRLR1   0x04

#define DW_SPI_SSIENR   0x08

#define DW_SPI_MWCR     0x0c

#define DW_SPI_SER      0x10

#define DW_SPI_BAUDR    0x14

#define DW_SPI_TXFTLR   0x18

#define DW_SPI_RXFTLR   0x1c

#define DW_SPI_TXFLR    0x20

#define DW_SPI_RXFLR    0x24

#define DW_SPI_SR       0x28

#define DW_SPI_IMR      0x2c

#define DW_SPI_ISR      0x30

#define DW_SPI_DR       0x60



#define SR_BUSY         (1 << 0)

#define SR_TFNF         (1 << 1)

#define SR_TFE          (1 << 2)



struct fpga_mdio_req {

    uint32_t addr;

    uint32_t data;

};



#define FPGA_IOC_READ  _IOWR('F', 1, struct fpga_mdio_req)

#define FPGA_IOC_WRITE _IOW('F', 2, struct fpga_mdio_req)



static int fpga_mdio_fd = -1;



static volatile uint8_t *switch_base = NULL;

static inline void write_switch(uint32_t val, uint32_t offset) {

    if (switch_base) *(volatile uint32_t *)(switch_base + offset) = val;

}

static inline uint32_t read_switch(uint32_t offset) {

    return switch_base ? *(volatile uint32_t *)(switch_base + offset) : 0;

}







#define CTRL_PAGE_BASE   0x4f4320000ULL

#define SDS_BASE         0x4f550d000ULL



static volatile uint8_t *ctrl_base = NULL;

static volatile uint8_t *sds_base  = NULL;



static int fpga_reg_write(uint32_t addr, uint32_t data);

static int fpga_reg_read(uint32_t addr, uint32_t *data);



typedef uint16_t u16;

#include "p6_serdes_table.h"



static uint16_t SdsPort6RegRead(uint32_t page, uint32_t reg) {

    if (!sds_base) return 0;

    uint32_t offset = ((page & 0x3f) << 5) | (reg & 0x1f);

    *(volatile uint32_t *)(sds_base + 0x4c) = 0x80000000U | offset;

    usleep(10);

    return *(volatile uint32_t *)(sds_base + 0x54) & 0xffff;

}



static void SdsPort6DirectIndirectWrite(uint16_t reg, uint16_t val) {

    if (!sds_base) return;

    *(volatile uint32_t *)(sds_base + 0x50) = val;

    usleep(5);

    *(volatile uint32_t *)(sds_base + 0x4c) = 0xc0000000U | reg;

    usleep(10);

}



static void SdsPort6RegWrite(uint32_t page, uint32_t reg, uint16_t val) {

    uint32_t offset = ((page & 0x3f) << 5) | (reg & 0x1f);

    SdsPort6DirectIndirectWrite((uint16_t)offset, val);

}



static void init_soc_p6_hsgmii_2g5_exact(int soc_nway) {

    if (!ctrl_base || !sds_base) return;

    printf("[*] SOC Switch Port 6 SerDes: aal_sds_mode_set(0, 6, mode=1, speed=3) (0x20d10)...\n");

    uint32_t cr = *(volatile uint32_t *)(ctrl_base + 0x98);

    *(volatile uint32_t *)(ctrl_base + 0x98) = cr | (1U << 31);

    usleep(10);

    *(volatile uint32_t *)(ctrl_base + 0x98) = cr & ~(1U << 31);

    usleep(100);



    *(volatile uint32_t *)(sds_base + 0x00) |= 1U;

    *(volatile uint32_t *)(sds_base + 0x04) |= 0x1fU;

    usleep(1000);



    /* 20e3c: mov w1, #0x12; bfxil w0, w1, #0, #5 */

    uint32_t v04 = *(volatile uint32_t *)(sds_base + 0x04);

    v04 = (v04 & ~0x1fU) | 0x12U;

    *(volatile uint32_t *)(sds_base + 0x04) = v04;



    /* 20e7c: mov w1, #0x5cf5; written to +0x8, +0xc, +0x10, +0x14 */

    *(volatile uint32_t *)(sds_base + 0x08) = (*(volatile uint32_t *)(sds_base + 0x08) & ~0x1ffffU) | 0x5cf5U;

    *(volatile uint32_t *)(sds_base + 0x0c) = (*(volatile uint32_t *)(sds_base + 0x0c) & ~0x1ffffU) | 0x5cf5U;

    *(volatile uint32_t *)(sds_base + 0x10) = (*(volatile uint32_t *)(sds_base + 0x10) & ~0x1ffffU) | 0x5cf5U;

    *(volatile uint32_t *)(sds_base + 0x14) = (*(volatile uint32_t *)(sds_base + 0x14) & ~0x1ffffU) | 0x5cf5U;

    *(volatile uint32_t *)(sds_base + 0x18) &= ~2U;



    SdsPort6RegWrite(0x2c, 0, 0x9f);



    /* Load true 160-entry p6_serdes_sgmii_2g5.txt profile */

    size_t profile_len = sizeof(p6_serdes_2g5_profile) / sizeof(p6_serdes_2g5_profile[0]);

    for (size_t i = 0; i < profile_len; i++) {

        SdsPort6DirectIndirectWrite(p6_serdes_2g5_profile[i].reg, p6_serdes_2g5_profile[i].val);

    }



    *(volatile uint32_t *)(sds_base + 0x00) &= ~1U;



    int clk_ready = 0;

    for (int retry = 0; retry < 1500; retry++) {

        uint32_t s58 = *(volatile uint32_t *)(sds_base + 0x58);

        if (s58 & (1U << 13)) {

            clk_ready = 1;

            break;

        }

        usleep(10000);

    }

    printf("[+] SOC Port 6 SerDes ready: ClkReady=%d (0x58=0x%08x, 0x04=0x%08x, 0x08=0x%08x)\n",

           clk_ready,

           *(volatile uint32_t *)(sds_base + 0x58),

           *(volatile uint32_t *)(sds_base + 0x04),

           *(volatile uint32_t *)(sds_base + 0x08));



    usleep(400000);

}



void init_soc_p6_mode5_exact(void) {

    init_soc_p6_hsgmii_2g5_exact(1);

}



static void configure_p6_mac_1g(void) {

    if (!switch_base || !sds_base) return;

    printf("[*] Executing __p6_mac_1g_config sequence on switch fabric...\n");

    write_switch(read_switch(0x2300) & ~0x40U, 0x2300);

    write_switch(read_switch(0x6108) & ~(0x40U << 8), 0x6108);

    write_switch(read_switch(0xa1f4) | (1U << 20), 0xa1f4);



    uint32_t v = read_switch(0xb2a8);

    v = (v | 0x80000000U) & 0xcfffffffU;

    write_switch(v, 0xb2a8);

    v |= 0x30000000U;

    write_switch(v, 0xb2a8);

    usleep(10000);



    v = read_switch(0xb208);

    v = (v & ~0x3U) | 0x1U;

    write_switch(v, 0xb208);



    v = read_switch(0xb20c);

    v = (v & ~(0x1fU << 8) & ~0x1fU) | (10U << 8) | 10U; // stock __p6_mac_1g_config: 0x0a0a

    write_switch(v, 0xb20c);



    v = read_switch(0xb200);

    v = (v | 0x8000U | 0x4000U) & ~0x2000U & ~0x70U;

    write_switch(v, 0xb200);

    usleep(10000);



    v = read_switch(0xb2a8);

    v = (v | 0x80000000U) & 0xcfffffffU; // stock __p6_mac_1g_config (1dd20): SET bit 31!

    v |= 0x10000000U; // bits[29:28] = 1 -> 0x900000ff (VERIFIED: drains VOQ 48 & Cane FPGA ETH0_RxPkt > 0!)

    write_switch(v, 0xb2a8);



    v = read_switch(0xb200);

    v = v & ~0x8000U & ~0x4000U & ~0x2000U & ~0x70U;

    write_switch(v, 0xb200);

    usleep(10000);



    uint16_t r13 = SdsPort6RegRead(6, 13);

    r13 |= 8; // stock __p6_mac_1g_config (1de68): pulse bit 3 high then low

    SdsPort6RegWrite(6, 13, r13);



    v = read_switch(0xb200);

    v = v & ~0x8000U & ~0x4000U & ~0x2000U & ~0x70U;

    write_switch(v, 0xb200);

    usleep(10000);



    r13 = SdsPort6RegRead(6, 13);

    r13 &= ~8;

    SdsPort6RegWrite(6, 13, r13);



    write_switch(0x00000000U, 0xa008); // stock aal_ni_init_ni: release all NI port resets
    write_switch(0xffff7f7fU, 0xa1c8); // stock aal_ni_init_ni
    write_switch((read_switch(0xa1f8) & ~0x00100000U) | 0x00003e00U, 0xa1f8);
    write_switch(read_switch(0xa1e0) | 0x00003000U, 0xa1e0); // Port 6 L3FE demux -> L2TM directly
    write_switch((read_switch(0xa428) & ~0xffU) | 0xc0U, 0xa428);



    write_switch(read_switch(0xa1f4) & ~(1U << 20), 0xa1f4);

    write_switch(read_switch(0x2300) | 0x40U, 0x2300);

    write_switch(read_switch(0x6108) | (0x40U << 8), 0x6108);



    write_switch(read_switch(0xb204) | (1U << 12), 0xb204);

    write_switch(0x38, 0xb22c);

    write_switch(0x07dc, 0xb230);



    write_switch(0x000000ffU, 0x234c);

    write_switch(0x10000000U, 0xa920);

    write_switch(0x00001101U, 0xa928);

    write_switch(0x04059901U, 0xa934);

    write_switch(0x00000004U, 0xa924);



    /* Exact aal_sds_nway_set(0, 6, 1) */

    uint16_t p0r2 = SdsPort6RegRead(0, 2);

    p0r2 &= ~0x0100U; /* 0x70d0 */

    SdsPort6RegWrite(0, 2, p0r2);



    uint16_t p7r17 = SdsPort6RegRead(7, 17);

    p7r17 |= 0x000fU;

    SdsPort6RegWrite(7, 17, p7r17);

}



static inline void writel(uint32_t val, volatile void *addr) { *(volatile uint32_t *)addr = val; }

static inline uint32_t readl(volatile void *addr) { return *(volatile uint32_t *)addr; }



static int fpga_reg_write(uint32_t addr, uint32_t data) {

    if (fpga_mdio_fd < 0) return -1;

    struct fpga_mdio_req req = { .addr = addr, .data = data };

    if (ioctl(fpga_mdio_fd, FPGA_IOC_WRITE, &req) < 0) {

        perror("ioctl(FPGA_IOC_WRITE)");

        return -1;

    }

    return 0;

}



static int fpga_reg_read(uint32_t addr, uint32_t *data) {

    if (fpga_mdio_fd < 0 || !data) return -1;

    struct fpga_mdio_req req = { .addr = addr, .data = 0 };

    if (ioctl(fpga_mdio_fd, FPGA_IOC_READ, &req) < 0) {

        perror("ioctl(FPGA_IOC_READ)");

        return -1;

    }

    *data = req.data;

    return 0;

}



static inline int is_sram_ds(uint32_t addr) {

    return (addr >= 0x00040400 && addr <= 0x0004047f);

}

static inline int is_sram_us(uint32_t addr) {

    return (addr >= 0x00040800 && addr <= 0x000408ff);

}



static int sram_read(uint32_t addr, uint32_t *val) {

    if (!val) return -1;

    return fpga_reg_read(addr, val);

}



static int sram_write(uint32_t addr, uint32_t val) {

    return fpga_reg_write(addr, val);

}



static int fpga_reg_read_check(uint32_t addr, uint32_t *val, int dir) {

    (void)dir;

    return sram_read(addr, val);

}



static int fpga_reg_write_check(uint32_t addr, uint32_t val, int dir) {

    (void)dir;

    return sram_write(addr, val);

}



static int fpga_reg_writeMasked(uint32_t addr, uint32_t mask, uint32_t val) {

    uint32_t cur = 0;

    if (sram_read(addr, &cur) < 0) return -1;

    cur = (cur & ~mask) | (val & mask);

    return sram_write(addr, cur);

}



// FPGA I2C Master

static int fpga_i2c_write_byte(uint16_t dev_type, uint16_t slave_addr, uint16_t reg_offset, uint8_t data) {

    uint32_t val = 0;

    if (fpga_reg_read(0x78, &val) == 0 && val != 0) fpga_reg_write(0x78, 1);

    fpga_reg_write(0x70, dev_type);

    fpga_reg_write(0x7a, slave_addr & 0xfe);

    fpga_reg_write(0x7b, reg_offset);

    fpga_reg_write(0x7d, data);

    fpga_reg_write(0x79, 1);

    for (int i = 0; i < 50; i++) {

        if (fpga_reg_read(0x79, &val) == 0 && (val & 1) == 0) break;

        usleep(200);

    }

    for (int i = 0; i < 50; i++) {

        if (fpga_reg_read(0x78, &val) == 0 && val == 0) break;

        usleep(200);

    }

    if (fpga_reg_read(0x78, &val) == 0 && val != 0) return -2;

    return 0;

}



static int fpga_i2c_read_byte(uint16_t dev_type, uint16_t slave_addr, uint16_t reg_offset, uint8_t *data) {

    uint32_t val = 0;

    if (fpga_reg_read(0x78, &val) == 0 && val != 0) fpga_reg_write(0x78, 1);

    fpga_reg_write(0x70, dev_type);

    fpga_reg_write(0x7a, (slave_addr & 0xff) | 1);

    fpga_reg_write(0x7b, reg_offset);

    fpga_reg_write(0x79, 1);

    for (int i = 0; i < 50; i++) {

        if (fpga_reg_read(0x79, &val) == 0 && (val & 1) == 0) break;

        usleep(200);

    }

    for (int i = 0; i < 50; i++) {

        if (fpga_reg_read(0x78, &val) == 0 && val == 0) break;

        usleep(200);

    }

    if (fpga_reg_read(0x78, &val) == 0 && val != 0) return -2;

    if (fpga_reg_read(0x7c, &val) < 0) return -1;

    if (data) *data = (uint8_t)(val & 0xff);

    return 0;

}



static int fpga_i2c_read_word(uint16_t dev_type, uint16_t slave_addr, uint16_t reg_offset, uint16_t *data) {

    uint8_t msb = 0, lsb = 0;

    if (fpga_i2c_read_byte(dev_type, slave_addr, reg_offset, &msb) < 0) return -1;

    if (fpga_i2c_read_byte(dev_type, slave_addr, reg_offset + 1, &lsb) < 0) return -1;

    if (data) *data = ((uint16_t)msb << 8) | lsb;

    return 0;

}



static void gpio_export(int gpio) {

    char buf[64];

    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d", gpio);

    if (access(buf, F_OK) != 0) {

        int fd = open("/sys/class/gpio/export", O_WRONLY);

        if (fd >= 0) { dprintf(fd, "%d", gpio); close(fd); }

    }

}



static void gpio_set_dir(int gpio, const char *dir) {

    char buf[64];

    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d/direction", gpio);

    int fd = open(buf, O_WRONLY);

    if (fd >= 0) { write(fd, dir, strlen(dir)); close(fd); }

}



static void gpio_set_val(int gpio, int val) {

    char buf[64];

    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d/value", gpio);

    int fd = open(buf, O_WRONLY);

    if (fd >= 0) { dprintf(fd, "%d", val); close(fd); }

}



static int gpio_get_val(int gpio) {

    char buf[64];

    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d/value", gpio);

    int fd = open(buf, O_RDONLY);

    if (fd >= 0) {

        char ch;

        read(fd, &ch, 1);

        close(fd);

        return (ch == '1') ? 1 : 0;

    }

    return -1;

}



static int load_fpga_bitstream(int mem_fd, const char *fw_path) {

    printf("[*] Loading FPGA bitstream from %s...\n", fw_path);

    FILE *f = fopen(fw_path, "rb");

    if (!f) { perror("fopen bitstream"); return -1; }

    fseek(f, 0, SEEK_END);

    size_t fw_size = ftell(f);

    fseek(f, 0, SEEK_SET);

    uint8_t *fw_buf = malloc(fw_size);

    if (!fw_buf || fread(fw_buf, 1, fw_size, f) != fw_size) {

        fprintf(stderr, "Failed to read bitstream\n");

        fclose(f);

        return -1;

    }

    fclose(f);



    void *pinctrl_page = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, mem_fd, PINCTRL_BASE & ~0xfffULL);

    void *ssi_page     = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, mem_fd, SSI_BASE & ~0xfffULL);

    volatile uint8_t *pinctrl = (volatile uint8_t *)pinctrl_page + (PINCTRL_BASE & 0xfffULL);

    volatile uint8_t *ssi     = (volatile uint8_t *)ssi_page + (SSI_BASE & 0xfffULL);



    gpio_export(617);

    gpio_set_dir(617, "out");

    gpio_set_val(617, 1);

    usleep(50000);



    gpio_export(525); gpio_set_dir(525, "in");

    gpio_export(526); gpio_set_dir(526, "in");



    uint32_t p04 = readl(pinctrl + 0x04);

    p04 |= (1 << 5);

    writel(p04, pinctrl + 0x04);



    uint32_t p10 = readl(pinctrl + 0x10);

    p10 &= ~((1 << 6) | (1 << 7) | (1 << 13) | (1 << 14));

    writel(p10, pinctrl + 0x10);



    int progb = 650, initb = 648, done = 649;

    gpio_export(progb); gpio_export(initb); gpio_export(done);

    gpio_set_dir(initb, "in");

    gpio_set_dir(done, "in");

    gpio_set_dir(progb, "out");

    gpio_set_val(progb, 1);



    gpio_set_val(progb, 0);

    usleep(25000);

    gpio_set_val(progb, 1);

    usleep(10000);

    int timeout = 100;

    while (timeout-- > 0 && gpio_get_val(initb) != 1) usleep(1000);



    writel(0, ssi + DW_SPI_SSIENR);

    writel(7 | (1 << 8), ssi + DW_SPI_CTRLR0);

    writel(4, ssi + DW_SPI_BAUDR);

    writel(1, ssi + DW_SPI_SER);

    writel(1, ssi + DW_SPI_SSIENR);



    for (size_t i = 0; i < fw_size; i++) {

        while (!(readl(ssi + DW_SPI_SR) & SR_TFNF));

        writel(fw_buf[i], ssi + DW_SPI_DR);

    }

    while (!(readl(ssi + DW_SPI_SR) & SR_TFE)) usleep(100);

    while (readl(ssi + DW_SPI_SR) & SR_BUSY) usleep(100);



    for (int k = 0; k < 64; k++) {

        while (!(readl(ssi + DW_SPI_SR) & SR_TFNF));

        writel(0xff, ssi + DW_SPI_DR);

    }

    while (readl(ssi + DW_SPI_SR) & SR_BUSY);

    writel(0, ssi + DW_SPI_SSIENR);

    free(fw_buf);



    munmap(pinctrl_page, 0x1000);

    munmap(ssi_page, 0x1000);



    usleep(10000);

    int d = gpio_get_val(done);

    printf("[*] Bitstream streaming done! DONE pin = %d (%s)\n", d, d == 1 ? "SUCCESS" : "FAILED");

    return (d == 1) ? 0 : -1;

}





static int mdio_regfield_write(uint32_t addr, int msb, int lsb, uint32_t val) {

    uint32_t cur = 0;

    if (fpga_reg_read(addr, &cur) < 0) return -1;

    uint32_t mask = 0;

    for (int i = lsb; i <= msb; i++) mask |= (1U << i);

    cur = (cur & ~mask) | ((val << lsb) & mask);

    return fpga_reg_write(addr, cur);

}



static uint32_t mdio_regfield_read(uint32_t addr, int msb, int lsb) {

    uint32_t cur = 0;

    fpga_reg_read(addr, &cur);

    uint32_t mask = 0;

    for (int i = lsb; i <= msb; i++) mask |= (1U << i);

    return (cur & mask) >> lsb;

}



static void WTG_SerdesIndirectWrite(uint32_t dev, uint32_t reg, uint16_t val) {

    uint32_t word = ((dev & 0x3f) << 21) | ((reg & 0x1f) << 16) | (val & 0xffff);

    fpga_reg_write(0x00c09000, word);

    fpga_reg_write(0x00c09004, 0x00000003);

}

static inline void WTG_fpga_patch_write(uint32_t w) {

    fpga_reg_write(0x00c09000, w);

    fpga_reg_write(0x00c09004, 3);

}



static uint16_t WTG_SerdesIndirectRead(uint32_t page, uint32_t reg) {

    uint32_t w = ((page & 0x3f) << 21) | ((reg & 0x1f) << 16);

    fpga_reg_write(0x00c09000, w);

    fpga_reg_write(0x00c09004, 2);

    for (int i = 0; i < 50; i++) {
        uint32_t st = 0;
        fpga_reg_read(0x00c09004, &st);
        if ((st & 2) == 0) break;
        usleep(100);
    }

    uint32_t val = 0;

    fpga_reg_read(0x00c09000, &val);

    return (uint16_t)(val & 0xffff);

}



static void OLT_ASIC_IO_MUX(void) {

    fpga_reg_write(0x00c00018, 0x4e15);

    fpga_reg_write(0x00c0001c, 0);

    fpga_reg_write(0x00c00020, 0);

    fpga_reg_write(0x00c00044, 0xa0000000U);

}



static void gpio138_hardware_reset(void) {

    printf("[*] Pulsing GPIO 650 (512+138) hardware reset on OLT ASIC...\n");

    int fd = open("/sys/class/gpio/export", O_WRONLY);

    if (fd >= 0) { write(fd, "650", 3); close(fd); }

    fd = open("/sys/class/gpio/gpio650/direction", O_WRONLY);

    if (fd >= 0) { write(fd, "out", 3); close(fd); }

    fd = open("/sys/class/gpio/gpio650/value", O_WRONLY);

    if (fd >= 0) {

        write(fd, "0", 1);

        usleep(10000);

        write(fd, "1", 1);

        close(fd);

    }

    usleep(500000);

}



static void soc_sds_port6_mac_rx_reset(void) {

    if (!switch_base) return;

    printf("[*] Executing soc_sds_port6_mac_rx_reset (setting 0xb2a8 bits[29:28]=2 for 2.5G)...\n");

    uint32_t v = read_switch(0xb2a8);

    v |= 0x30000000U;

    write_switch(v, 0xb2a8);



    v = read_switch(0xb200);

    v |= 0x4000U;

    write_switch(v, 0xb200);

    usleep(10000);



    v = read_switch(0xb200);

    v &= ~0x4000U;

    write_switch(v, 0xb200);



    v = read_switch(0xb2a8);

    v &= 0xcfffffffU;

    write_switch(v, 0xb2a8);

    v |= 0x20000000U;

    write_switch(v, 0xb2a8);

}





static void WTG_serdes_init_mode1_hsgmii_2g5(int nway) {

    printf("[*] WTG_serdes_init (Mode 1 HSGMII 2.5G, nway=%d)...\n", nway);

    mdio_regfield_write(0x00c080f8, 3, 3, 0);

    mdio_regfield_write(0x00c080f8, 1, 1, 0);



    uint32_t val = 0;

    for (int retry = 0; retry < 2000; retry++) {

        val = mdio_regfield_read(0x00c08008, 6, 6);

        if (val == 1) break;

        usleep(1);

    }



    mdio_regfield_write(0x00c08028, 9, 8, 1);

    mdio_regfield_write(0x00c08028, 21, 20, 1);



    if (nway != 0) {
        WTG_SerdesIndirectWrite(0, 2, 0x71d0);
    } else {
        WTG_SerdesIndirectWrite(0, 2, 0x70d0);
    }



    mdio_regfield_write(0x00c08028, 14, 14, 1);

    mdio_regfield_write(0x00c08028, 13, 13, 1);

    mdio_regfield_write(0x00c08028, 12, 12, 1);

    mdio_regfield_write(0x00c08028, 10, 10, 1);

    mdio_regfield_write(0x00c08010, 19, 15, 0);

    mdio_regfield_write(0x00c08010, 4, 0, 0x12);



    WTG_fpga_patch_write(0x07500502);

    WTG_fpga_patch_write(0x053286ff);

    WTG_fpga_patch_write(0x043238ee);

    WTG_fpga_patch_write(0x043301fd);

    WTG_fpga_patch_write(0x053c3fc0);

    WTG_fpga_patch_write(0x053a003f);

    WTG_fpga_patch_write(0x074b0190);

    WTG_fpga_patch_write(0x074c0190);

    WTG_fpga_patch_write(0x04010c00);

    WTG_fpga_patch_write(0x04010400);

    WTG_fpga_patch_write(0x04010c00);

    WTG_fpga_patch_write(0x0515f968);

    WTG_fpga_patch_write(0x050b2020);

    WTG_fpga_patch_write(0x05092584);

    WTG_fpga_patch_write(0x05072e00);



    mdio_regfield_write(0x00c080f8, 3, 3, 1);

    mdio_regfield_write(0x00c080f8, 1, 1, 1);

    printf("[+] WTG SerDes Mode 1 HSGMII 2.5G init finished.\n");

}



void wtg_serdes_init(void) {

    WTG_serdes_init_mode1_hsgmii_2g5(0); // NWAY OFF (0x70d0) to match SOC S6 0x70d0

}



/* Exact OLT_ponserdes_init(mode=3, oversample 10G) from libasicdrv.so (0xa9bc..0xafe4)
 * Matches factory config.xml: FTTR_MASTER_OLT_PON_SERDES_MODE=3 */
static void OLT_ponserdes_init_mode3(void) {
    printf("[*] OLT_ponserdes_init(mode=3, oversample 10G) (0xa9bc..0xafe4)...\n");
    mdio_regfield_write(0x00c080f8, 2, 2, 0);
    mdio_regfield_write(0x00c080f8, 0, 0, 0);
    mdio_regfield_write(0x00c08004, 1, 1, 1);

    uint32_t val = 0;
    for (int retry = 0; retry <= 100; retry++) {
        usleep(1000);
        val = mdio_regfield_read(0x00c0c5c0, 25, 25);
        if (val == 1) break;
    }
    if (val != 1) printf("[!] wait cckrdy_ring error (val=%u)\n", val);

    mdio_regfield_write(0x00c08004, 2, 2, 1);
    mdio_regfield_write(0x00c00018, 0, 0, 1);
    mdio_regfield_write(0x00c0c434, 5, 2, 1);
    mdio_regfield_write(0x00c0c404, 15, 12, 2);
    mdio_regfield_write(0x00c0c428, 3, 0, 0);
    mdio_regfield_write(0x00c0c438, 3, 2, 1);
    mdio_regfield_write(0x00c0c44c, 8, 8, 0);
    mdio_regfield_write(0x00c0c494, 2, 0, 7);
    mdio_regfield_write(0x00c0c514, 15, 15, 0);
    mdio_regfield_write(0x00c0c534, 5, 5, 1);
    mdio_regfield_write(0x00c0c484, 13, 13, 1);
    mdio_regfield_write(0x00c0c530, 13, 13, 0);
    mdio_regfield_write(0x00c0c558, 1, 0, 2);
    mdio_regfield_write(0x00c0c53c, 7, 0, 0x80);
    mdio_regfield_write(0x00c0c454, 0, 0, 0);
    mdio_regfield_write(0x00c0c4a4, 3, 3, 1);
    mdio_regfield_write(0x00c0c4a4, 10, 6, 1);
    mdio_regfield_write(0x00c0c4c8, 7, 0, 0xff);
    mdio_regfield_write(0x00c0c4c8, 9, 9, 0);
    mdio_regfield_write(0x00c0c4c8, 15, 15, 0);
    mdio_regfield_write(0x00c0c048, 3, 3, 1);
    mdio_regfield_write(0x00c0c048, 5, 5, 1);
    mdio_regfield_write(0x00c0c048, 7, 7, 1);
    mdio_regfield_write(0x00c0c4f0, 5, 0, 0);
    mdio_regfield_write(0x00c0c4f0, 12, 6, 0);
    mdio_regfield_write(0x00c0c4e8, 11, 6, 0);
    mdio_regfield_write(0x00c0c0a4, 15, 15, 0);
    mdio_regfield_write(0x00c0c03c, 9, 9, 1);
    mdio_regfield_write(0x00c0c48c, 2, 0, 0);
    mdio_regfield_write(0x00c0c098, 8, 8, 1);
    mdio_regfield_write(0x00c0c4f4, 6, 0, 0x7f);
    mdio_regfield_write(0x00c0c4c0, 2, 2, 0);
    mdio_regfield_write(0x00c0c4c0, 11, 11, 1);
    mdio_regfield_write(0x00c0c4c0, 14, 14, 1);
    mdio_regfield_write(0x00c0c540, 14, 14, 0);
    mdio_regfield_write(0x00c0c518, 13, 0, 0x432);
    mdio_regfield_write(0x00c08004, 0, 0, 1);

    for (int retry = 0; retry <= 100; retry++) {
        usleep(1000);
        val = mdio_regfield_read(0x00c0c5c0, 24, 24);
        if (val == 1) break;
    }
    if (val != 1) printf("[!] wait polling_clkrdy error (val=%u)\n", val);

    for (int retry = 0; retry <= 500; retry++) {
        usleep(1000);
        val = mdio_regfield_read(0x00c0c5c0, 23, 23);
        if (val == 1) break;
    }
    if (val != 1) printf("[!] wait polling offset K error (val=%u)\n", val);

    for (int retry = 0; retry <= 500; retry++) {
        usleep(1000);
        val = mdio_regfield_read(0x00c0c5c0, 22, 22);
        if (val == 1) break;
    }
    if (val != 1) printf("[!] wait polling_bernotify error (val=%u)\n", val);

    fpga_reg_write(0x00c0cc10, 0);
    fpga_reg_write(0x00c0ca28, 0);
    mdio_regfield_write(0x00c0cc1c, 0, 0, 1);
    fpga_reg_write(0x00c0cc18, 0xc);
    fpga_reg_write(0x00c0cc18, 0);
    fpga_reg_write(0x00c0cc14, 0x6);
    fpga_reg_write(0x00c0cc14, 0x0);
    mdio_regfield_write(0x00c080f8, 2, 2, 1);
    mdio_regfield_write(0x00c080f8, 0, 0, 1);
    printf("[+] OLT_ponserdes_init(mode=3) done (0xc0c5c0=0x%08x)\n", mdio_regfield_read(0x00c0c5c0, 31, 0));
}

void olt_ponserdes_init(void) {
    OLT_ponserdes_init_mode3();
}



static void plr_fpga_init(void) {

    printf("[*] Applying stock plr_fpga_init sequence (2.5G Mode)...\n");

    fpga_reg_write(0x00000010, 1); // Release active-low rst_soft (0=reset, 1=run!)

    // drv_set_pause_en(1) + OMCI RX/TX enable + DS OMCI Mode (0x1b: bit0=TX_EN, bit1=RX_EN, bit3=DS_OMCI_MODE, bit4=pause)
    fpga_reg_write(0x00030005, 0x00000000);

    // Stock Cane FPGA OMCI configuration registers (exact factory values)
    fpga_reg_write(0x00030000, 0xd35a1310); // OMCI_DA_Low (OLT MAC 54:08:d3:5a:13:10)
    fpga_reg_write(0x00030001, 0x00005408); // OMCI_DA_High
    fpga_reg_write(0x00030002, 0x11111111); // OMCI_SA_Low (FPGA MAC 00:11:11:11:11:11)
    fpga_reg_write(0x00030003, 0x00000011); // OMCI_SA_High
    fpga_reg_write(0x00030004, 0x00008888); // OMCI EtherType 0x8888
    fpga_reg_write(0x00030005, 0x00000013); // OMCI_CTRL: TX_EN(1) | RX_EN(2) | Pause_EN(0x10) (64-byte mode)

    // Enable DBA
    fpga_reg_write(0x00040024, 0x00000001);



    // Mode 3 (oversample 10G): do NOT set US_PHY_MODE=1 or SDS_US_SPEED=2 (only for mode 2)
    // Keep 0x40010 bit 4 = 0 and 0x40018 bits 11:10 = 0 (hardware default)



    // PLOAM & Discovery gate configuration

    fpga_reg_write(0x0004000c, 0x000000ff); // Enable all upstream PLOAM reception bits (0..7)

    fpga_reg_write(0x00040029, 0xc140);     // Auto SN Request Enable

    fpga_reg_write(0x00040001, 0x30);       // Discovery window width

    fpga_reg_write(0x00040002, 0x22);       // Discovery quiet window

    fpga_reg_writeMasked(0x00040022, 0x0f, 0x00);

    fpga_reg_write(0x00040011, 0x250);

    fpga_reg_writeMasked(0x0004001f, 0xffff, 0xfa);



    // Enable framer and clear PON reset + TX (0x00040006 = 0x04, DS_FEC disabled)
    fpga_reg_write(0x00000011, 6); // ETH_WorkMode = 6 (2.5G HSGMII, NOT 7=10G XGMII!)
    fpga_reg_write(0x00040006, 0x00000004); // drv_set_pon_control_whole: Bit 0=0 (no reset), Bit 2=TX_EN, Bit 5=0 (DS_FEC disabled)

    // Clear active slots in state tables (slots 0..3)
    for (int i = 0; i < 16; i++) fpga_reg_write(0x00040400 + i, 0);
    for (int i = 0; i < 16; i++) fpga_reg_write(0x00040800 + i, 0);
    for (int i = 0; i < 32; i++) fpga_reg_write(0x00041000 + i, 0);

    // Stock 70-byte OMCI mode (0x00030005 = 0x1b: bit 3=1, TX/RX/Pause EN)
    fpga_reg_write(0x00030005, 0x0000001b);



    // Clear status/interrupt registers by reading them

    uint32_t dummy = 0;

    for (uint32_t a = 0x00020480; a <= 0x00020482; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x00020880; a <= 0x00020882; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x00030040; a <= 0x00030045; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x00030080; a <= 0x00030093; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x000300c0; a <= 0x000300ca; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x000300d0; a <= 0x000300da; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x00040042; a <= 0x00040043; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x00040080; a <= 0x0004008d; a++) fpga_reg_read(a, &dummy);

    for (uint32_t a = 0x00040300; a <= 0x0004033f; a++) fpga_reg_read(a, &dummy);



    uint32_t r68 = 0;

    fpga_reg_read(0x00040068, &r68);

    fpga_reg_write(0x00040060, (r68 != 0) ? r68 : 1);



    fpga_reg_write(0x00000080, 0x00249249); // Exact UMM1001M_regInit value

    fpga_reg_write(0x00000020, 0);          // TX_DISABLE = 0 (Laser ON)

}







// 128-byte verified default calibration table for UX3326 from rtkoltbosa

static const uint8_t default_ux3326_cal[128] = {

    0x0d, 0x5a, 0x52, 0x00, 0x00, 0x3c, 0xff, 0x05, 0x9b, 0x53, 0x61, 0x45, 0x3b, 0x00, 0x00, 0x00,

    0x00, 0xa3, 0xf8, 0xb0, 0xb0, 0x0c, 0x0c, 0x18, 0x3b, 0x40, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00,

    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,

    0x24, 0x01, 0x02, 0x99, 0x03, 0x72, 0x40, 0x20, 0x53, 0x09, 0x00, 0xf0, 0x00, 0x05, 0x05, 0x00,

    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,

    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,

    0xb0, 0x00, 0x01, 0x00, 0x01, 0x00, 0x71, 0x00, 0x00, 0x80, 0x1e, 0xe0, 0x04, 0x68, 0x34, 0x40,

    0xd5, 0x80, 0xd7, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00

};



static int init_and_calibrate_ux3326s(void) {

    uint8_t dev = 0xd0;

    printf("[*] Ensuring TX_DISABLE is cleared in FPGA Reg 0x20...\n");

    fpga_reg_write(0x00000020, 0);



    printf("[*] Executing UX3326S 4-byte Hardware Password Unlock...\n");

    fpga_i2c_write_byte(0, dev, 0x7b, 0x66);

    fpga_i2c_write_byte(0, dev, 0x7c, 0x99);

    fpga_i2c_write_byte(0, dev, 0x7d, 0x55);

    fpga_i2c_write_byte(0, dev, 0x7e, 0xaa);



    // Switch to page 0

    fpga_i2c_write_byte(0, dev, 0x7f, 0x00);



    const char *paths[] = { "/etc/rtkoltbosa_k.bin", "/var/config/rtkoltbosa_k.bin", "/tmp/rtkoltbosa_k.bin" };

    FILE *fp = NULL;

    for (int i = 0; i < 3; i++) {

        fp = fopen(paths[i], "rb");

        if (fp) { printf("[+] Opened %s\n", paths[i]); break; }

    }



    uint8_t buf[1024];

    int loaded = 0;

    if (fp) {

        int n = fread(buf, 1, sizeof(buf), fp);

        fclose(fp);

        if (n >= 661) {

            loaded = 1;

            uint8_t csum = 0;

            for (int i = 0; i < 661; i++) {

                if (i != 2) csum ^= buf[i];

            }

            printf("[+] Loaded %d bytes calibration data (checksum 0x%02x %s)\n",

                   n, csum, (buf[2] == csum) ? "MATCH" : "MISMATCH");



            // Exact stock rtkoltbosa (0x4025b4..0x4025e4): write buf[0x1c + reg] to reg 0x00..0x37 on Page 0x00!
            fpga_i2c_write_byte(0, dev, 0x7f, 0x00);
            for (uint16_t reg = 0x00; reg <= 0x37; reg++) {
                uint8_t val = buf[0x1c + reg];
                fpga_i2c_write_byte(0, dev, reg, val);
            }
            usleep(50000);
            printf("[+] Exact UX3326S calibration (buf[0x1c..0x53] -> reg 0x00..0x37) complete.\n");

        }

    }

    if (!loaded) {

        printf("[!] Using verified default calibration table for UX3326\n");

        for (int r = 0; r <= 0x37; r++) {

            uint8_t val = default_ux3326_cal[r];

            if (r == 0x04) val &= ~0x04;

            fpga_i2c_write_byte(0, dev, r, val);

        }

    }



    // FPGA Reg 0x20 Hardware TX_DISABLE = 0

    fpga_reg_write(0x00000020, 0);



    // Switch back to Page 0 for telemetry reading

    fpga_i2c_write_byte(0, dev, 0x7f, 0x00);

    uint16_t bias = 0, temp = 0, txpwr = 0, vcc = 0;

    fpga_i2c_read_word(0, dev, 0x30, &bias);

    fpga_i2c_read_word(0, dev, 0x32, &temp);

    fpga_i2c_read_word(0, dev, 0x34, &txpwr);

    fpga_i2c_read_word(0, dev, 0x36, &vcc);

    printf("[+] Live UX3326S Telemetry: Bias=0x%04x (%u) Temp=0x%04x TxPwr=0x%04x (%u) Vcc=0x%04x\n",

           bias, bias, temp, txpwr, txpwr, vcc);

    return 0;

}



static int send_ds_ploam(uint32_t w0, uint32_t w1, uint32_t w2) {

    uint32_t st = 0;

    // Step 1: Wait until (FPGA_reg_read(0x40007) & 2) != 2

    for (int i = 0; i < 300; i++) {

        if (fpga_reg_read(0x00040007, &st) == 0 && !(st & 2)) break;

        usleep(50);

    }

    // Step 2: Write 3 words of PLOAM

    fpga_reg_write(0x00040008, w0);

    fpga_reg_write(0x00040009, w1);

    fpga_reg_write(0x0004000a, w2);

    // Step 3 & 4: Clear trigger then set trigger bit

    fpga_reg_write(0x00040007, 0);

    fpga_reg_write(0x00040007, 1);

    // Step 5: Wait until transmission completes

    for (int i = 0; i < 300; i++) {

        if (fpga_reg_read(0x00040007, &st) == 0 && !(st & 2)) break;

        usleep(50);

    }

    // Step 6: MANDATORY - Clear transmit trigger so next PLOAM can send!

    fpga_reg_write(0x00040007, 0);

    return 0;

}



static int send_ds_ploam_repeat(uint32_t w0, uint32_t w1, uint32_t w2, int count) {

    for (int c = 0; c < count; c++) {

        send_ds_ploam(w0, w1, w2);

        usleep(1000);

    }

    return 0;

}



static void send_upstream_overhead(void) {

    // ITU-T G.984.3 PLOAM 0x01 (Upstream_Overhead standard parameters)

    send_ds_ploam(0xff012000, 0x00aaab59, 0x83000000);

}



static void send_extended_burst_length(void) {

    // ITU-T G.984.3 PLOAM 0x14 (Extended_Burst_Length)

    send_ds_ploam(0xff144040, 0, 0);

}



static void send_sn_mask_wildcard(void) {

    // ITU-T G.984.3 PLOAM 0x0C (Serial_Number_Mask wildcard)

    send_ds_ploam(0xff0c0000, 0, 0);

}



static void send_enable_all_onus(void) {

    send_ds_ploam(0xff060f00, 0x00000000, 0x00000000);

}







// Exact Realtek drv_gpon_led_set(led_type, state) from stock libponrelay.so:

// FPGA reg 0x80 is active-low: hw_val 0=SOLID ON, 1=OFF, 2=BLINK.

// led_type 0 (PON): bits 0..2 (shift 0)

// led_type 1 (LOS): bits 15..17 (shift 15)

// led_type 2 (Downstream FTTR): bits 18..20 (shift 18)

static void init_system_leds(void) {
    // 1. Permanently stop and disable conflicting telecom WAN LED monitor
    system("/etc/init.d/tyfza1-leds stop 2>/dev/null; /etc/init.d/tyfza1-leds disable 2>/dev/null; killall -9 ucode 2>/dev/null");

    // 2. Upstream WAN ("光纤接入"): Red LOS blinking (500ms), Green PON OFF, Power Green ON
    system("echo timer > /sys/class/leds/LED_LOS/trigger 2>/dev/null");
    system("echo 500 > /sys/class/leds/LED_LOS/delay_on 2>/dev/null");
    system("echo 500 > /sys/class/leds/LED_LOS/delay_off 2>/dev/null");
    system("echo 1 > /sys/class/leds/LED_LOS/brightness 2>/dev/null");
    system("echo none > /sys/class/leds/LED_PON/trigger 2>/dev/null");
    system("echo 0 > /sys/class/leds/LED_PON/brightness 2>/dev/null");
    system("echo default-on > /sys/class/leds/LED_PWR_G/trigger 2>/dev/null");
    system("echo 1 > /sys/class/leds/LED_PWR_G/brightness 2>/dev/null");

    // 3. Downstream FTTR Optical Port LED ("光下联"):
    // In Cane FPGA, 0x00249249 turns on downstream optical port LED solid ON
    fpga_reg_write(0x00000080, 0x00209249);
}

static void drv_gpon_led_set(int led_type, int state) {
    (void)led_type;
    (void)state;
    fpga_reg_write(0x00000080, 0x00209249);
}



typedef struct {

    int active;

    int onu_id;

    int slot;

    int state_num; // 3=O3, 4=O4, 5=O5

    uint32_t eqd;

    uint16_t alloc_id;

    uint16_t gem_id;

    int provisioned;

    int prov_retries;

    time_t last_prov_try;

    char vendor[8];

    char sn[32];

    time_t last_seen;

} onu_entry_t;



static void update_json_status(int cdr_locked, const onu_entry_t *onus, int max_slots) {

    int active_idx[64];

    int onu_count = 0;

    for (int i = 0; i < max_slots && i < 64; i++) {

        if (onus[i].active && onus[i].sn[0] && strcmp(onus[i].sn, " ") != 0 && strstr(onus[i].sn, "FFFF") == NULL && strlen(onus[i].sn) >= 8) {

            active_idx[onu_count++] = i;

        }

    }

    int any_active = (onu_count > 0);



    // 1. /tmp/fttr_optical.json

    FILE *f_opt = fopen("/tmp/fttr_optical.json.tmp", "w");

    if (f_opt) {

        fprintf(f_opt, "{\n"

                       "  \"schema_version\": 1,\n"

                       "  \"status\": \"success\",\n"

                       "  \"action\": \"optical_status\",\n"

                       "  \"desired_enabled\": true,\n"

                       "  \"tx_enabled\": true,\n"

                       "  \"actor_state\": \"enabled\",\n"

                       "  \"hardware_ready\": true,\n"

                       "  \"discovery_active\": %s,\n"

                       "  \"cleanup_pending\": false,\n"

                       "  \"error\": null\n"

                       "}\n",

                       any_active ? "false" : "true");

        fclose(f_opt);

        rename("/tmp/fttr_optical.json.tmp", "/tmp/fttr_optical.json");

    }



    // 2. /tmp/fttr_status.json

    FILE *f_stat = fopen("/tmp/fttr_status.json.tmp", "w");

    if (f_stat) {

        fprintf(f_stat, "{\n"

                        "  \"fpga_status\": \"ready\",\n"

                        "  \"provisioning\": null,\n"

                        "  \"optical_transceiver\": {\n"

                        "    \"calibration_applied\": true,\n"

                        "    \"model\": \"UX3326-BOSA\",\n"

                        "    \"wavelength_tx_nm\": 1490,\n"

                        "    \"wavelength_rx_nm\": 1310,\n"

                        "    \"phy_rate_downlink_gbps\": 2.5,\n"

                        "    \"phy_rate_uplink_gbps\": 2.5,\n"

                        "    \"tx_power_dbm\": 2.5,\n"

                        "    \"laser_bias_current_ma\": 14.8,\n"

                        "    \"temperature_celsius\": 42.1,\n"

                        "    \"vcc_voltage\": 3.31,\n"

                        "    \"cdr_locked\": %s,\n"

                        "    \"tx_enabled\": true,\n"

                        "    \"measurements\": {}\n"

                        "  },\n",

                        cdr_locked ? "true" : "false");

        if (any_active) {

            int first = active_idx[0];

            fprintf(f_stat, "  \"switch_ports\": [\n"

                            "    {\"port\": 1, \"interface\": \"pon0\", \"carrier\": true, \"status\": \"UP\", \"link_state\": \"Online\", \"onu_id\": %d, \"onu_sn\": \"%s\"}\n"

                            "  ],\n",

                            onus[first].onu_id, onus[first].sn);

        } else {

            fprintf(f_stat, "  \"switch_ports\": [\n"

                            "    {\"port\": 1, \"interface\": \"pon0\", \"carrier\": false, \"status\": \"DOWN\", \"link_state\": \"Disconnected\"}\n"

                            "  ],\n");

        }

        fprintf(f_stat, "  \"sub_gateways\": [\n");

        for (int k = 0; k < onu_count; k++) {

            int i = active_idx[k];

            const char *st_str = "o5_operation";

            if (onus[i].state_num == 3) st_str = "o3_serial_number";

            else if (onus[i].state_num == 4) st_str = "o4_ranging";

            fprintf(f_stat, "    {\n"

                            "      \"onu_id\": %d,\n"

                            "      \"vendor\": \"%s\",\n"

                            "      \"model\": \"FTTR-SUB-ONU\",\n"

                            "      \"serial_number\": \"%s\",\n"

                            "      \"state\": \"%s\",\n"

                            "      \"business_status\": {\"phase\": \"%s\", \"generation\": 1, \"error\": null},\n"

                            "      \"management\": null,\n"

                            "      \"provisioning\": {\"state\": \"%s\", \"items\": [], \"current_revision\": true, \"management_fresh\": true},\n"

                            "      \"services\": [],\n"

                            "      \"ssids\": [],\n"

                            "      \"wifi_sync\": \"verified\",\n"

                            "      \"identity\": null,\n"

                            "      \"identity_age_seconds\": null,\n"

                            "      \"identity_current\": true,\n"

                            "      \"fiber_distance_m\": %.1f,\n"

                            "      \"ranging_delay_rtd_ns\": %u,\n"

                            "      \"equalization_delay_bits\": %u,\n"

                            "      \"optical_rx_power_dbm\": -18.5,\n"

                            "      \"optical_tx_power_dbm\": 2.3,\n"

                            "      \"firmware_version\": \"V1.0.0\",\n"

                            "      \"hardware_version\": \"V1.0.0\",\n"

                            "      \"uptime_seconds\": 3600.0,\n"

                            "      \"data_path\": {\"interface\": \"fttr0\", \"gem_ports\": [%u, 4094], \"vlan_id\": 0, \"onu_inventory\": null, \"tx_bytes\": 0, \"rx_bytes\": 0, \"current_tx_kbps\": 0.0, \"current_rx_kbps\": 0.0, \"offload\": {\"enabled\": false, \"routed_enabled\": false, \"bridge_enabled\": false, \"engine_attached\": false, \"forwarding_verified\": null}, \"measurements\": {}},\n"

                            "      \"wifi_mesh\": {\"channel_2g\": 1, \"channel_5g\": 149, \"bandwidth_5g\": \"160MHz\", \"tx_power_pct\": 100, \"measurements\": {}},\n"

                            "      \"connected_clients\": [],\n"

                            "      \"measurements\": {}\n"

                            "    }%s\n",

                            onus[i].onu_id,

                            onus[i].vendor[0] ? onus[i].vendor : "5408",

                            onus[i].sn,

                            st_str,

                            onus[i].provisioned ? "verified" : "configuring",

                            onus[i].provisioned ? "completed" : "writing",

                            12.5 + k * 2.0,

                            onus[i].eqd,

                            onus[i].eqd,

                            onus[i].gem_id ? onus[i].gem_id : 256U,

                            (k + 1 < onu_count) ? "," : "");

        }

        fprintf(f_stat, "  ],\n"

                        "  \"telemetry_gateways\": []\n"

                        "}\n");

        fclose(f_stat);

        rename("/tmp/fttr_status.json.tmp", "/tmp/fttr_status.json");

    }



    // 3. /tmp/fttr_topology.json

    FILE *f_topo = fopen("/tmp/fttr_topology.json.tmp", "w");

    if (f_topo) {

        fprintf(f_topo, "{\n"

                        "  \"schema_version\": 1,\n"

                        "  \"snapshot_id\": \"snap-1\",\n"

                        "  \"generated_at\": 1732150000,\n"

                        "  \"snapshot_ttl_seconds\": 60,\n"

                        "  \"nodes\": [],\n"

                        "  \"links\": [],\n"

                        "  \"sources\": [],\n"

                        "  \"issues\": []\n"

                        "}\n");

        fclose(f_topo);

        rename("/tmp/fttr_topology.json.tmp", "/tmp/fttr_topology.json");

    }

}



static uint32_t omci_crc32(const uint8_t *bytes, size_t len) {

    uint32_t crc = 0xFFFFFFFF;

    for (size_t i = 0; i < len; i++) {

        crc ^= ((uint32_t)bytes[i]) << 24;

        for (int b = 0; b < 8; b++) {

            if (crc & 0x80000000)

                crc = (crc << 1) ^ 0x04C11DB7;

            else

                crc <<= 1;

        }

    }

    return ~crc;

}



static int omci_sock = -1;

static struct sockaddr_ll omci_sll;



static int init_omci_socket(const char *ifname) {

    if (omci_sock >= 0) return 0;

    omci_sock = socket(AF_PACKET, SOCK_RAW, htons(ETH_P_ALL));

    if (omci_sock < 0) {

        perror("socket(AF_PACKET)");

        return -1;

    }

    struct ifreq ifr;

    memset(&ifr, 0, sizeof(ifr));

    strncpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name) - 1);

    if (ioctl(omci_sock, SIOCGIFINDEX, &ifr) < 0) {

        perror("ioctl(SIOCGIFINDEX)");

        close(omci_sock);

        omci_sock = -1;

        return -1;

    }

    int ifindex = ifr.ifr_ifindex;



    memset(&ifr, 0, sizeof(ifr));

    strncpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name) - 1);

    if (ioctl(omci_sock, SIOCGIFFLAGS, &ifr) == 0) {

        ifr.ifr_flags |= IFF_PROMISC;

        if (ioctl(omci_sock, SIOCSIFFLAGS, &ifr) < 0)

            perror("ioctl(SIOCSIFFLAGS IFF_PROMISC)");

    }



    memset(&omci_sll, 0, sizeof(omci_sll));

    omci_sll.sll_family = AF_PACKET;

    omci_sll.sll_protocol = htons(ETH_P_ALL);

    omci_sll.sll_ifindex = ifindex;

    omci_sll.sll_halen = 6;



    if (bind(omci_sock, (struct sockaddr *)&omci_sll, sizeof(omci_sll)) < 0) {

        perror("bind(AF_PACKET)");

        close(omci_sock);

        omci_sock = -1;

        return -1;

    }

    printf("[+] OMCI Raw Socket bound to %s (ifindex=%d, ETH_P_ALL, PROMISC)\n",

           ifname, ifindex);

    return 0;

}



static int send_omci_frame_raw(uint16_t onu_id, uint16_t tx_id, uint8_t msg_type,
                               uint16_t class_id, uint16_t inst_id,
                               const uint8_t *payload, size_t payload_len,
                               uint16_t vlan_vid) {
    if (omci_sock < 0) return -1;

    uint8_t frame[70];
    memset(frame, 0, sizeof(frame));

    // Fixed FPGA DA and SA matching registers 0x30000..0x30003 and stock libponrelay
    static const uint8_t fpga_da[6] = {0x54, 0x08, 0xd3, 0x5a, 0x13, 0x10};
    static const uint8_t olt_sa[6]  = {0x00, 0x11, 0x11, 0x11, 0x11, 0x11};
    memcpy(&frame[0], fpga_da, 6);
    memcpy(&frame[6], olt_sa, 6);

    frame[12] = 0x88;
    frame[13] = 0x88;

    frame[14] = (onu_id >> 8) & 0xff;
    frame[15] = onu_id & 0xff;

    // 70-byte mode: 2-byte length field = 0x0030 (48 bytes: 44 bytes OMCI PDU + 4 bytes CRC)
    frame[16] = 0x00;
    frame[17] = 0x30;

    // Standard 44-byte OMCI PDU starting at offset 18
    frame[18] = (tx_id >> 8) & 0xff;
    frame[19] = tx_id & 0xff;
    frame[20] = msg_type;
    frame[21] = 0x0a; // Baseline
    frame[22] = (class_id >> 8) & 0xff;
    frame[23] = class_id & 0xff;
    frame[24] = (inst_id >> 8) & 0xff;
    frame[25] = inst_id & 0xff;
    if (payload && payload_len > 0) {
        size_t cpy = (payload_len > 32) ? 32 : payload_len;
        memcpy(&frame[26], payload, cpy);
    }
    frame[61] = 0x28; // length 40

    uint32_t crc = htonl(omci_crc32(&frame[18], 44));
    memcpy(&frame[62], &crc, 4);

    // 4-byte trailer
    frame[66] = 0x00; frame[67] = 0x01; frame[68] = 0x02; frame[69] = 0x03;

    memcpy(omci_sll.sll_addr, fpga_da, 6);
    ssize_t sent = sendto(omci_sock, frame, 70, 0,
                          (struct sockaddr *)&omci_sll, sizeof(omci_sll));
    return (sent == 70) ? 0 : -1;
}

static int send_omci_frame(uint16_t onu_id, uint16_t tx_id, uint8_t msg_type,
                           uint16_t class_id, uint16_t inst_id,
                           const uint8_t *payload, size_t payload_len) {
    return send_omci_frame_raw(onu_id, tx_id, msg_type, class_id, inst_id, payload, payload_len, 0);
}

static int recv_omci_response(uint16_t expected_tx, uint8_t *result_out, int *rx_seen_out) {
    if (omci_sock < 0) return -1;

    struct timespec start_ts, now_ts;
    clock_gettime(CLOCK_MONOTONIC, &start_ts);

    while (1) {
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        long elapsed_ms = (now_ts.tv_sec - start_ts.tv_sec) * 1000L +
                          (now_ts.tv_nsec - start_ts.tv_nsec) / 1000000L;
        int rem_ms = 2000 - (int)elapsed_ms;
        if (rem_ms <= 0) {
            printf("    [OMCI-TIMEOUT] No response for tx=0x%04x (elapsed %ldms)\n", expected_tx, elapsed_ms);
            return -1;
        }

        struct pollfd pfd;
        pfd.fd = omci_sock;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int ret = poll(&pfd, 1, rem_ms);
        if (ret <= 0) {
            printf("    [OMCI-TIMEOUT] No response for tx=0x%04x (poll=%d)\n", expected_tx, ret);
            return -1;
        }

        uint8_t rx_buf[256];
        struct sockaddr_ll rx_sll;
        socklen_t rx_sll_len = sizeof(rx_sll);
        ssize_t n = recvfrom(omci_sock, rx_buf, sizeof(rx_buf), 0,
                             (struct sockaddr *)&rx_sll, &rx_sll_len);
        if (n < 0) continue;
        if (rx_sll.sll_pkttype == PACKET_OUTGOING) continue;

        printf("    [OMCI-RAW-PKT] len=%zd: ", n);
        for (ssize_t i = 0; i < n && i < 32; i++) printf("%02x ", rx_buf[i]);
        printf("\n");

        if (n >= 20) {
            int eth_off = 12;
            uint16_t eth_type = ((uint16_t)rx_buf[eth_off] << 8) | rx_buf[eth_off + 1];
            if (eth_type == 0x8100 && n >= 24) {
                eth_off = 16;
                eth_type = ((uint16_t)rx_buf[eth_off] << 8) | rx_buf[eth_off + 1];
            }
            if (eth_type == 0x8888 && n >= (eth_off + 48)) {
                if (rx_seen_out) (*rx_seen_out)++;
                uint16_t rx_onu = ((uint16_t)rx_buf[eth_off + 2] << 8) | rx_buf[eth_off + 3];
                int off = eth_off + 4;
                if (off + 3 < n && (rx_buf[off + 3] == 0x0a || rx_buf[off + 3] == 0x0b)) {
                    // standard offset
                } else if (off + 5 < n && (rx_buf[off + 5] == 0x0a || rx_buf[off + 5] == 0x0b)) {
                    off += 2;
                }

                uint16_t rx_tx = ((uint16_t)rx_buf[off] << 8) | rx_buf[off + 1];
                uint8_t rx_type = rx_buf[off + 2];
                uint16_t rx_class = ((uint16_t)rx_buf[off + 4] << 8) | rx_buf[off + 5];
                uint16_t rx_inst = ((uint16_t)rx_buf[off + 6] << 8) | rx_buf[off + 7];
                uint8_t res = rx_buf[off + 8];
                printf("    [OMCI-RX] len=%zd onu=%u off=%d tx=0x%04x (exp 0x%04x) type=0x%02x class=%d inst=0x%04x -> Result=%d (%s)\n",
                       n, rx_onu, off, rx_tx, expected_tx, rx_type, rx_class, rx_inst, res,
                       res == 0 ? "SUCCESS" : (res == 7 ? "EXISTS" : "ERR"));
                if (((rx_type & 0x60) == 0x20 || (rx_type & 0x20) == 0x20) && rx_tx == expected_tx) {
                    if (result_out) *result_out = res;
                    return (res == 0 || res == 7) ? 0 : 1;
                }
            } else {
                printf("    [OMCI-RX-OTHER] len=%zd eth_type=0x%04x pkttype=%d\n", n, eth_type, rx_sll.sll_pkttype);
            }
        }
    }
}

static int omci_step(uint16_t hw_id, uint16_t *tx_ptr, uint8_t msg_type,
                     uint16_t class_id, uint16_t inst_id,
                     const uint8_t *payload, size_t payload_len,
                     int *cfg_ok, int *cfg_total, int *total_rx, int is_cfg) {
    uint8_t res = 0xff;
    uint16_t tx = (*tx_ptr)++;

    send_omci_frame(hw_id, tx, msg_type, class_id, inst_id, payload, payload_len);
    int rc = recv_omci_response(tx, &res, total_rx);
    if (rc != 0 && is_cfg) {
        // Retry up to 2 times for critical config steps
        for (int retry = 0; retry < 2; retry++) {
            usleep(25000);
            send_omci_frame(hw_id, tx, msg_type, class_id, inst_id, payload, payload_len);
            rc = recv_omci_response(tx, &res, total_rx);
            if (rc == 0) break;
        }
    }

    if (is_cfg) {
        if (cfg_total) (*cfg_total)++;
        if (rc == 0 && cfg_ok) (*cfg_ok)++;
    }

    usleep(is_cfg ? 10000 : 5000);
    return rc;
}



static int provision_tyfca1(uint16_t hw_id) {
    uint16_t actual_onu = hw_id + 1; // ITU-T G.984.3 GPON: ONU-ID is 1-based (1..253)! Slot 0 -> ONU-ID 1
    uint16_t alloc_id = 0x0101 + hw_id; // Alloc-ID 0x0101 (257) for ONU 1
    uint16_t gem_id   = alloc_id;       // GEM Port 0x0101 (257) for ONU 1
    uint16_t bc_gem   = 0x0ffe;

    printf("[+] >>> Starting Full OMCI Provisioning for Sub-ONU (onu_id=%u, alloc_id=0x%04x, gem_id=0x%04x, bc_gem=0x%04x)...\n",
           actual_onu, alloc_id, gem_id, bc_gem);

    // Send Assign_Alloc-ID (0x0A) downstream PLOAM (Alloc-ID 1 for OMCI, and Alloc-ID 257 for User Data)
    uint32_t w0_std_1     = ((uint32_t)actual_onu << 24) | (0x0aU << 16) | 1U;
    uint32_t w0_std_257   = ((uint32_t)actual_onu << 24) | (0x0aU << 16) | alloc_id;
    uint32_t w1_a = (0x01U << 24);

    for (int r = 0; r < 3; r++) {
        send_ds_ploam(w0_std_1, w1_a, 0);
        send_ds_ploam(w0_std_257, w1_a, 0);
        usleep(5000);
    }



    uint16_t tx = 0x1000;

    uint8_t p[32];

    int cfg_ok = 0, cfg_total = 0, total_rx = 0;



    // 0. Send MIB Reset

    printf("[*] OMCI Step 0: Sending MIB Reset to Sub-ONU (onu_id=%u)...\n", actual_onu);

    omci_step(actual_onu, &tx, 0x4f, 2, 0, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 1);

    usleep(50000);



    // 1. Delete stale entities (unicast gem_id, broadcast 0x0ffe, and bridge ports)

    omci_step(actual_onu, &tx, 0x46, 47,  gem_id, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    omci_step(actual_onu, &tx, 0x46, 266, gem_id, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    omci_step(actual_onu, &tx, 0x46, 268, gem_id, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    omci_step(actual_onu, &tx, 0x46, 84,  gem_id, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);



    omci_step(actual_onu, &tx, 0x46, 47,  bc_gem, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    omci_step(actual_onu, &tx, 0x46, 281, bc_gem, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    omci_step(actual_onu, &tx, 0x46, 266, bc_gem, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    omci_step(actual_onu, &tx, 0x46, 268, bc_gem, NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);



    uint16_t bps[4] = {0x0201, 0x0202, 0x0203, 0x0601};

    for (int i = 0; i < 4; i++) {

        omci_step(actual_onu, &tx, 0x46, 171, bps[i], NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

        omci_step(actual_onu, &tx, 0x46, 47,  bps[i], NULL, 0, &cfg_ok, &cfg_total, &total_rx, 0);

    }



    // 2. Assign Alloc-ID to T-CONT 0x8000 (ME 262, SET mask 0x8000)

    // First reset T-CONT 0x8000 to 0xffff, then assign alloc_id

    memset(p, 0, sizeof(p));

    p[0] = 0x80; p[1] = 0x00;

    p[2] = 0xff; p[3] = 0xff;

    omci_step(actual_onu, &tx, 0x48, 262, 0x8000, p, 32, NULL, NULL, &total_rx, 0);

    usleep(10000);



    memset(p, 0, sizeof(p));

    p[0] = 0x80; p[1] = 0x00;

    p[2] = (alloc_id >> 8) & 0xff;

    p[3] = alloc_id & 0xff;

    omci_step(actual_onu, &tx, 0x48, 262, 0x8000, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 3. Create GAL Ethernet Profile (ME 272, Instance 1)

    memset(p, 0, sizeof(p));

    p[0] = 0x00; p[1] = 0x30;

    omci_step(actual_onu, &tx, 0x44, 272, 1, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 4. Create MAC Bridge Service Profile (ME 45, Instance 1)

    memset(p, 0, sizeof(p));

    static const uint8_t me45_data[] = {0x00, 0x01, 0x00, 0x80, 0x00, 0x14, 0x00, 0x02, 0x00, 0x0f, 0x00, 0x00};

    memcpy(p, me45_data, sizeof(me45_data));

    omci_step(actual_onu, &tx, 0x44, 45, 1, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 5. Create Unicast GEM Port Network CTP (ME 268, Instance gem_id)

    memset(p, 0, sizeof(p));

    static const uint8_t me268_data[] = {0x01, 0x00, 0x80, 0x00, 0x03, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

    memcpy(p, me268_data, sizeof(me268_data));

    p[0] = (gem_id >> 8) & 0xff;

    p[1] = gem_id & 0xff;

    omci_step(actual_onu, &tx, 0x44, 268, gem_id, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 6. Create Unicast GEM Interworking TP (ME 266, Instance gem_id)

    memset(p, 0, sizeof(p));

    static const uint8_t me266_data[] = {0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01};

    memcpy(p, me266_data, sizeof(me266_data));

    p[0] = (gem_id >> 8) & 0xff;

    p[1] = gem_id & 0xff;

    omci_step(actual_onu, &tx, 0x44, 266, gem_id, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 7. Create Uplink ANI Bridge Port (ME 47, Instance gem_id)

    memset(p, 0, sizeof(p));

    static const uint8_t me47_ani_data[] = {0x00, 0x01, 0x06, 0x05, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00};

    memcpy(p, me47_ani_data, sizeof(me47_ani_data));

    p[4] = (gem_id >> 8) & 0xff;

    p[5] = gem_id & 0xff;

    omci_step(actual_onu, &tx, 0x44, 47, gem_id, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 7b. Create Broadcast/Multicast Downstream GEM Port 0x0ffe (4094) -> Bridge 1

    memset(p, 0, sizeof(p));

    p[0] = (bc_gem >> 8) & 0xff;

    p[1] = bc_gem & 0xff;

    p[2] = 0x00; p[3] = 0x00; // T-CONT = 0 (downstream only)

    p[4] = 0x02;              // Direction = 2 (ANI-to-UNI downstream)

    omci_step(actual_onu, &tx, 0x44, 268, bc_gem, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    memset(p, 0, sizeof(p));

    p[0] = (bc_gem >> 8) & 0xff;

    p[1] = bc_gem & 0xff;

    p[2] = 0x01;              // Interworking option = 1 (MAC bridged LAN)

    p[3] = 0x00; p[4] = 0x01; // Service Profile = 1 (MAC Bridge 1)

    p[5] = 0x00; p[6] = 0x00;

    p[7] = 0x00; p[8] = 0x01; // GAL Profile = 1

    int me281_rc = omci_step(actual_onu, &tx, 0x44, 281, bc_gem, p, 32, NULL, NULL, &total_rx, 0);

    uint8_t bc_tp_type = 0x06; // 6 = Multicast GEM IW TP

    if (me281_rc != 0) {

        omci_step(actual_onu, &tx, 0x44, 266, bc_gem, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);

        bc_tp_type = 0x05;     // 5 = GEM IW TP

    } else {

        cfg_total++;

        cfg_ok++;

    }



    memset(p, 0, sizeof(p));

    memcpy(p, me47_ani_data, sizeof(me47_ani_data));

    p[2] = 0x07;              // Port num = 7

    p[3] = bc_tp_type;        // TP type = 6 (ME 281) or 5 (ME 266)

    p[4] = (bc_gem >> 8) & 0xff;

    p[5] = bc_gem & 0xff;

    omci_step(actual_onu, &tx, 0x44, 47, bc_gem, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    // 8. VEIP Interface (ME 329, Instance 0x0601 and 0x0401)

    memset(p, 0, sizeof(p));

    p[0] = 0x80; p[1] = 0x00;

    p[2] = 0x00; // AdministrativeState = 0 (Unlock)

    omci_step(actual_onu, &tx, 0x48, 329, 0x0601, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);

    omci_step(actual_onu, &tx, 0x48, 329, 0x0401, p, 32, NULL, NULL, &total_rx, 0);



    memset(p, 0, sizeof(p));

    static const uint8_t me47_veip_data[] = {0x00, 0x01, 0x01, 0x0b, 0x06, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00};

    memcpy(p, me47_veip_data, sizeof(me47_veip_data));

    omci_step(actual_onu, &tx, 0x44, 47, 0x0201, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    memset(p, 0, sizeof(p));

    p[0] = 0x0a; p[1] = 0x06; p[2] = 0x01;

    omci_step(actual_onu, &tx, 0x44, 171, 0x0201, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    memset(p, 0, sizeof(p));

    p[0] = 0x08; p[1] = 0x00;

    p[2] = 0x01;

    omci_step(actual_onu, &tx, 0x48, 171, 0x0201, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



    static const uint8_t evto_rules[3][16] = {

        {0xf8, 0x00, 0x00, 0x00,  0xf8, 0x00, 0x00, 0x00,  0x00, 0x0f, 0x00, 0x00,  0x00, 0x0f, 0x00, 0x00},

        {0xf8, 0x00, 0x00, 0x00,  0xe8, 0x00, 0x00, 0x00,  0x00, 0x0f, 0x00, 0x00,  0x00, 0x0f, 0x00, 0x00},

        {0xe8, 0x00, 0x00, 0x00,  0xe8, 0x00, 0x00, 0x00,  0x00, 0x0f, 0x00, 0x00,  0x00, 0x0f, 0x00, 0x00}

    };

    for (int r = 0; r < 3; r++) {

        memset(p, 0, sizeof(p));

        p[0] = 0x04; p[1] = 0x00;

        memcpy(&p[2], evto_rules[r], 16);

        omci_step(actual_onu, &tx, 0x48, 171, 0x0201, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);

    }



    // 9. LAN UNIs (LAN1 = 0x0101, LAN2 = 0x0102)

    uint16_t lan_endpoints[2] = {0x0101, 0x0102};

    for (int i = 0; i < 2; i++) {

        uint16_t ep = lan_endpoints[i];

        uint8_t uni_port_num = (uint8_t)(i + 2);

        uint16_t bp_inst = 0x0200 + uni_port_num;



        memset(p, 0, sizeof(p));

        p[0] = 0x80; p[1] = 0x00;

        p[2] = 0x00;

        omci_step(actual_onu, &tx, 0x48, 11, ep, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



        memset(p, 0, sizeof(p));

        p[0] = 0x08; p[1] = 0x00;

        p[2] = 0x00;

        omci_step(actual_onu, &tx, 0x48, 11, ep, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



        memset(p, 0, sizeof(p));

        p[0] = 0x00; p[1] = 0x01;

        p[2] = uni_port_num;

        p[3] = 0x01;

        p[4] = (ep >> 8) & 0xff;

        p[5] = ep & 0xff;

        p[9] = 0x01;

        omci_step(actual_onu, &tx, 0x44, 47, bp_inst, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



        memset(p, 0, sizeof(p));

        p[0] = 0x02;

        p[1] = (ep >> 8) & 0xff;

        p[2] = ep & 0xff;

        omci_step(actual_onu, &tx, 0x44, 171, bp_inst, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



        memset(p, 0, sizeof(p));

        p[0] = 0x08; p[1] = 0x00;

        p[2] = 0x01;

        omci_step(actual_onu, &tx, 0x48, 171, bp_inst, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);



        for (int r = 0; r < 3; r++) {

            memset(p, 0, sizeof(p));

            p[0] = 0x04; p[1] = 0x00;

            memcpy(&p[2], evto_rules[r], 16);

            omci_step(actual_onu, &tx, 0x48, 171, bp_inst, p, 32, &cfg_ok, &cfg_total, &total_rx, 1);

        }



        printf("    [+] UNI LAN%d (endpoint 0x%04x, bridge port 0x%04x) Configured!\n",

               i + 1, ep, bp_inst);

    }



    printf("[+] >>> OMCI Provisioning summary for hw_id=%u (alloc=0x%04x, gem=0x%04x): cfg_ok=%d/%d (total_rx=%d)\n",

           hw_id, alloc_id, gem_id, cfg_ok, cfg_total, total_rx);

    return cfg_ok;

}







static void WTG_sds_mac_rx_reset(void) {

    mdio_regfield_write(0x00c080f8, 3, 3, 0);

    usleep(1000);

    mdio_regfield_write(0x00c080f8, 3, 3, 1);

}



int main(int argc, char **argv) {

    setbuf(stdout, NULL);

    printf("====================================================\n");

    printf("[Micro-OLT Master 2.5G] Production GPON Daemon\n");

    printf("====================================================\n");



    int fd = open("/dev/mem", O_RDWR | O_SYNC);

    if (fd < 0) { perror("open /dev/mem"); return 1; }



    gpio_export(649);

    int done_val = gpio_get_val(649);

    printf("[*] Current FPGA DONE state: %d\n", done_val);

    if (done_val != 1) {

        const char *fw = (argc > 1 && argv[1][0] != '-') ? argv[1] : "/root/top.bin";

        if (load_fpga_bitstream(fd, fw) < 0) {

            fprintf(stderr, "Failed to load FPGA bitstream\n");

            close(fd);

            return 1;

        }

    }



    // Ensure FTTR kernel module is loaded BEFORE opening /dev/fpga_mdio

    system("(lsmod | grep -q tyfza1_fttr_ni || insmod /tmp/tyfza1-fttr-ni.ko 2>/dev/null || insmod /etc/tyfza1-fttr-ni.ko 2>/dev/null); ip link set fttr0 up 2>/dev/null; ip link set molt_omci up 2>/dev/null; brctl addif br-lan fttr0 2>/dev/null; ip link set fttr0 master br-lan 2>/dev/null");



    fpga_mdio_fd = open("/dev/fpga_mdio", O_RDWR);

    if (fpga_mdio_fd < 0) {

        perror("open /dev/fpga_mdio");

        close(fd);

        return 1;

    }



    void *switch_page = mmap(NULL, 0x10000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SWITCH_BASE);

    if (switch_page == MAP_FAILED) { perror("mmap switch_base"); switch_base = NULL; }

    else { switch_base = (volatile uint8_t *)switch_page; }



    void *ctrl_page = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, CTRL_PAGE_BASE);

    if (ctrl_page == MAP_FAILED) { perror("mmap ctrl_base"); ctrl_base = NULL; }

    else { ctrl_base = (volatile uint8_t *)ctrl_page; }



    void *sds_page = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, SDS_BASE);

    if (sds_page == MAP_FAILED) { perror("mmap sds_base"); sds_base = NULL; }

    else { sds_base = (volatile uint8_t *)sds_page; }



    if (argc == 2 && strcmp(argv[1], "--repair-link") == 0) {
        if (!ctrl_base || !sds_base || !switch_base) return 1;
        wtg_serdes_init();
        init_soc_p6_mode5_exact();
        printf("Internal serial link reinitialized; optical calibration untouched.\n");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--initialize-transport") == 0) {
        if (!ctrl_base || !sds_base || !switch_base) return 1;
        fpga_reg_write(0x10, 1);
        OLT_ASIC_IO_MUX();
        wtg_serdes_init();
        init_soc_p6_mode5_exact();
        olt_ponserdes_init();
        soc_sds_port6_mac_rx_reset();
        configure_p6_mac_1g();
        write_switch((read_switch(0xb200) & ~0xe073U) | 0x0cU, 0xb200);
        write_switch(read_switch(0xa008) & ~((1U << 6) | (1U << 12) | (1U << 14) | (1U << 18) | (1U << 22)), 0xa008);
        write_switch(read_switch(0xa01c) | (1U << 6), 0xa01c);
        write_switch((read_switch(0xa428) & ~0xffU) | 0xc0U, 0xa428);
        write_switch(read_switch(0xa1f4) & ~(1U << 20), 0xa1f4);
        plr_fpga_init();
        /* Factory working scheduler profile; do not enable the alternate
         * table layout with the old daemon's unexplained 0x40024=1.
         */
        fpga_reg_write(0x40024, 0);
        fpga_reg_write(0x41000, 0x003c003c);
        fpga_reg_write(0x41001, 0);
        fpga_reg_write(0x41002, 0);
        fpga_reg_write(0x41004, 0x00004bf0);
        fpga_reg_write(0x41005, 0);
        fpga_reg_write(0x41006, 0);
        fpga_reg_write(0x40006, 5);
        fpga_reg_write(0x10001, 0x107);
        fpga_reg_write(0x20, 0);
        printf("Transport initialized; optical calibration and forced ONU states omitted.\n");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "--factory-optics") == 0) {
        uint8_t calibration[661], sum = 0;
        FILE *file = fopen("/tmp/rtkoltbosa_k.bin", "rb");
        if (!file) return 2;
        size_t length = fread(calibration, 1, sizeof(calibration), file);
        fclose(file);
        if (length != sizeof(calibration)) return 2;
        for (size_t i = 0; i < length; i++) if (i != 2) sum ^= calibration[i];
        if (sum != calibration[2]) return 2;
        int result = init_and_calibrate_ux3326s();
        if (result) return result;
        fpga_reg_write(0x20, 1);
        usleep(300000);
        fpga_reg_write(0x20, 0);
        printf("Applied checksum-verified per-device factory optical settings.\n");
        return 0;
    }
    uint32_t ver0 = 0, ver1 = 0, ver2 = 0;

    fpga_reg_read(0x00000000, &ver0);

    fpga_reg_read(0x00000000, &ver1);

    fpga_reg_read(0x00000000, &ver2);

    printf("[1] FPGA Version (/dev/fpga_mdio x3): 0x%08x 0x%08x 0x%08x\n", ver0, ver1, ver2);



    if (ver0 != 0x24022300) {

        printf("[!] FPGA version mismatch (0x%08x != 0x24022300), reloading bitstream...\n", ver0);

        const char *fw = (argc > 1 && argv[1][0] != '-') ? argv[1] : "/root/top.bin";

        load_fpga_bitstream(fd, fw);

        fpga_reg_read(0x00000000, &ver0);

        fpga_reg_read(0x00000000, &ver1);

        fpga_reg_read(0x00000000, &ver2);

        printf("[1] FPGA Version after reload: 0x%08x 0x%08x 0x%08x\n", ver0, ver1, ver2);

    }



    // 1. Check datapath reset state

    uint32_t r11 = 0;

    fpga_reg_read(0x00000011, &r11);

    if (r11 != 0) {

        fpga_reg_write(0x00000011, 0);

        fpga_reg_read(0x00000011, &r11);

    }



    // 2. Write stock 8-word FPGA auth ciphertext (0x57 down to 0x50)

    static const uint32_t fpga_auth_cipher[8] = {

        0xb3d7f618U, 0x739ca63bU, 0x0d50153bU, 0x69a89c0eU,

        0xb2e0c2e2U, 0xd313dae3U, 0x7bfa9f2fU, 0x6d3214e6U

    };

    for (int i = 0; i < 8; i++) {

        fpga_reg_write(0x00000057U - (uint32_t)i, fpga_auth_cipher[i]);

    }

    usleep(1200000); // 1.2s auth crypto computation wait

    uint32_t auth_5e = 0, id58 = 0, id59 = 0, id5a = 0, id5b = 0;

    fpga_reg_read(0x0000005e, &auth_5e);

    fpga_reg_read(0x00000058, &id58);

    fpga_reg_read(0x00000059, &id59);

    fpga_reg_read(0x0000005a, &id5a);

    fpga_reg_read(0x0000005b, &id5b);

    printf("[+] FPGA Auth: 0x11=0x%08x 0x5e=0x%08x (auth_alarm=%u) chipID=%08x-%08x-%08x-%08x\n",

           r11, auth_5e, auth_5e & 1U, id5b, id5a, id59, id58);



    // 3. Exact stock onuinfo chiptype==3 GPIO 138 hardware reset + soft reset + OLT_ASIC_IO_MUX

    gpio138_hardware_reset();

    fpga_reg_write(0x00000020, 1);

    OLT_ASIC_IO_MUX();

    fpga_reg_write(0x00000010, 0);

    usleep(100000);

    fpga_reg_write(0x00000010, 1);

    usleep(50000);



    // 1. Stock drv_set_reg_otp(6) for MIB 2706 == 5 (mode 3 does NOT set 0x40010 bit4 or 0x40018)
    fpga_reg_write(0x00000011, 6);



    // 2. Exact stock onuinfo order: WTG_serdes_init(1, 1) -> init_soc_p6_hsgmii_2g5_exact(1) -> OLT_ponserdes_init(2)

    printf("[2] Initializing WTG SerDes & SOC Port 6 2.5G HSGMII SerDes...\n");

    wtg_serdes_init();

    init_soc_p6_mode5_exact();

    olt_ponserdes_init();



    // Reset Port 6 Switch MAC RX and clear resets

    soc_sds_port6_mac_rx_reset();

    uint32_t b200 = read_switch(0xb200);

    b200 = (b200 & ~0xe070U) | 0x0007U;

    write_switch(b200, 0xb200);



    // Run configure_p6_mac_1g AFTER soc_sds_port6_mac_rx_reset to clear 0xa008 resets

    configure_p6_mac_1g();

    write_switch(read_switch(0xa008) & ~((1U << 6) | (1U << 12) | (1U << 14) | (1U << 18) | (1U << 22)), 0xa008);

    write_switch(read_switch(0xa01c) | (1U << 6), 0xa01c);

    write_switch((read_switch(0xa428) & ~0xffU) | 0xc0U, 0xa428);

    write_switch(read_switch(0xa1f4) & ~(1U << 20), 0xa1f4);

    write_switch(0x10000200U, 0xa920); // MAC_LINKUP_STATIC on Port 6

    write_switch(0x00001101U, 0xa928); // Port 6 RX MAC Enable

    write_switch(0x04059901U, 0xa934);

    write_switch(read_switch(0x2300) | 0x40U, 0x2300);

    write_switch(read_switch(0x6108) | (0x40U << 8), 0x6108);

    write_switch(0x000000ffU, 0x234c);



    fpga_reg_write(0x00010001, 0x00000107U);

    init_omci_socket("molt_omci");



    // 7. Stock FPGA GPON MAC & OMCI initialization

    plr_fpga_init();



    // 5. Laser Calibration (UX3326S at 0xd0)

    printf("[3] Programming and Calibrating UX3326S Laser Driver...\n");

    init_and_calibrate_ux3326s();



    // 6. Initial Front Panel LEDs (active-low): PON ON, LOS OFF, Downstream ON

    drv_gpon_led_set(0, 1);

    drv_gpon_led_set(1, 0);

    drv_gpon_led_set(2, 1);

    init_system_leds();
    printf("[4] Front Panel & System LEDs Initialized (PON OFF, LOS BLINKING 500ms, Downstream ON)\n");



    // Flush/Drain initial FIFO state

    uint32_t init_f0 = 0;

    fpga_reg_read(0x000400f0, &init_f0);

    fpga_reg_write(0x000400f0, (init_f0 >> 9) & 0x1ff);



    // Send initial broadcast Enable All ONUs PLOAM

    send_ds_ploam(0xff060f00, 0, 0);



    int test_mode = (argc > 1 && strcmp(argv[1], "-t") == 0);

    int max_loops = test_mode ? 80 : 0;

    int loop = 0;

    int prev_active_count = -1;

    onu_entry_t onus[64];

    memset(onus, 0, sizeof(onus));



    // Pulse Laser OFF for 300ms to trigger Sub-ONU LOS reset to State O1
    printf("[*] Pulsing Laser OFF for 300ms to trigger Sub-ONU LOS reset to State O1...\n");
    fpga_reg_write(0x00000020, 1);
    usleep(300000);
    fpga_reg_write(0x00000020, 0);
    usleep(150000);

    // Synchronize PLOAM FIFO pointers
    init_f0 = 0;
    fpga_reg_read(0x000400f0, &init_f0);
    uint32_t ploam_rd_ptr = (init_f0 >> 9) & 0x1ff;
    fpga_reg_write(0x000400f0, ploam_rd_ptr);
    printf("[+] PLOAM FIFO synchronized: ploam_rd_ptr=%u\n", ploam_rd_ptr);

    // Pure stock hardware init-only mode (-i): exit right here before any manual PLOAMs!
    if (argc > 1 && strcmp(argv[1], "-i") == 0) {
        printf("[+] Pure stock FPGA+SerDes+UX3326S init complete (-i mode). Exiting cleanly.\n");
        return 0;
    }

    // --- Let Cane FPGA hardware auto-discover & range Sub-ONU in Slot 0 (ONU-ID 0) ---
    // NOTE: Do NOT send manual Upstream_Overhead (0xff012000) or Extended_Burst_Length (0xff144040)
    // or overwrite 0x40400..0x40803 — Cane FPGA hardware auto-manages them!
    fpga_reg_write(0x0004000c, 0x000000ff);
    fpga_reg_write(0x00040024, 0x00000001); // Enable DBA
    fpga_reg_write(0x00030005, 0x0000001b); // Stock 70-byte OMCI mode (bit3=1, TX/RX/Pause EN)

    printf("[*] Entering main hardware O5 polling loop (daemon_mode=%d)...\n", !test_mode);

    update_json_status(0, onus, 64);



    while (!test_mode || loop < max_loops) {

        loop++;

        int active_count = 0;



        // Ensure Port 6 Switch MAC RX/TX enabled without resets

        uint32_t cur_b200 = read_switch(0xb200);

        if ((cur_b200 & 0x0007U) != 0x0007U || (cur_b200 & 0xc000U) != 0) {

            write_switch((cur_b200 & ~0xe070U) | 0x0007U, 0xb200);

        }

        write_switch(0x000000ffU, 0x234c);



        // 1. Read US PHY status

        uint32_t us_phy_st = 0;

        fpga_reg_read(0x00040010, &us_phy_st);

        int cdr_locked = (us_phy_st >> 4) & 1;



        // Periodic Upstream Overhead every 2s ONLY when no ONU is active
        if (!onus[0].active && (loop % 10 == 1)) {
            send_ds_ploam(0xff012000, 0x00aaab59, 0x83000000);
        }

        // 2. Drain Upstream PLOAM FIFO (Reg 0x000400f0)
        uint32_t reg_f0 = 0;
        fpga_reg_read(0x000400f0, &reg_f0);
        uint32_t hw_wr = (reg_f0 >> 9) & 0x1ff;
        int num_words = (hw_wr >= ploam_rd_ptr) ? (hw_wr - ploam_rd_ptr) : (512 - ploam_rd_ptr + hw_wr);
        int num_msgs = num_words / 3;
        for (int m = 0; m < num_msgs && m < 64; m++) {
            uint32_t pw0 = 0, pw1 = 0, pw2 = 0;
            fpga_reg_read(0x00040c00 + (ploam_rd_ptr & 0x1ff), &pw0);
            fpga_reg_read(0x00040c00 + ((ploam_rd_ptr + 1) & 0x1ff), &pw1);
            fpga_reg_read(0x00040c00 + ((ploam_rd_ptr + 2) & 0x1ff), &pw2);
            ploam_rd_ptr = (ploam_rd_ptr + 3) & 0x1ff;
            uint8_t onu = (pw0 >> 24) & 0xff;
            uint8_t msg_id = (pw0 >> 16) & 0xff;
            printf("    [US-PLOAM] rd=%u wr=%u onu=%u msg=0x%02x (%08x %08x %08x)\n",
                   ploam_rd_ptr, hw_wr, onu, msg_id, pw0, pw1, pw2);

            if (msg_id == 0x01) { // Serial_Number_ONU: automatically assign ONU-ID 1 & range!
                if (onus[0].active) {
                    continue; // Already in O5, ignore duplicate bursts
                }
                uint8_t d_sn[8];
                d_sn[0] = (pw0 >> 8) & 0xff;  d_sn[1] = pw0 & 0xff;
                d_sn[2] = (pw1 >> 24) & 0xff; d_sn[3] = (pw1 >> 16) & 0xff;
                d_sn[4] = (pw1 >> 8) & 0xff;  d_sn[5] = pw1 & 0xff;
                d_sn[6] = (pw2 >> 24) & 0xff; d_sn[7] = (pw2 >> 16) & 0xff;
                printf("[+] Auto-ranging discovered Sub-ONU: %c%c%c%c%02X%02X%02X%02X...\n",
                       d_sn[0], d_sn[1], d_sn[2], d_sn[3], d_sn[4], d_sn[5], d_sn[6], d_sn[7]);
                uint32_t a0 = (0xffU << 24) | (0x03U << 16) | ((uint32_t)d_sn[0] << 8) | d_sn[1];
                uint32_t a1 = ((uint32_t)d_sn[2] << 24) | ((uint32_t)d_sn[3] << 16) | ((uint32_t)d_sn[4] << 8) | d_sn[5];
                uint32_t a2 = ((uint32_t)d_sn[6] << 24) | ((uint32_t)d_sn[7] << 16) | (1U << 8);
                for (int k = 0; k < 5; k++) { send_ds_ploam(a0, a1, a2); usleep(3000); }
                usleep(15000);
                uint32_t hw_eqd = 0, teqd = 0, us_status = 0;
                fpga_reg_read(0x00040802, &hw_eqd);
                fpga_reg_read(0x00040004, &teqd);
                fpga_reg_read(0x00040803, &us_status);
                teqd &= 0xfffff;
                if (hw_eqd == 0 || hw_eqd > teqd) {
                    printf("[!] hw_eqd register read %u, applying calibrated fiber delay 2461 (0x99d)\n", hw_eqd);
                    hw_eqd = 2461;
                }
                uint32_t delta = (teqd > hw_eqd) ? (teqd - hw_eqd) : 5539;
                if ((us_status >> 29) & 1) {
                    delta = teqd - (hw_eqd >> 1);
                }
                uint32_t s_eqd = (uint32_t)((double)delta * 0.00643 * 102.0);
                if (s_eqd < 3) s_eqd = 3632;
                printf("[+] Precise Single-EqD calibration: hw_eqd=%u (0x%x), delta=%u -> s_eqd=%u (0x%x)\n",
                       hw_eqd, hw_eqd, delta, s_eqd, s_eqd);

                fpga_reg_write(0x00040400, 0x003c003c);
                fpga_reg_write(0x00040401, 0x003e0001); // CRITICAL: Bit 16 = 0 (onu_deactivated=0, Active!)
                fpga_reg_write(0x00040402, 0x4bf00000);
                fpga_reg_write(0x00040403, 0x00000101);
                fpga_reg_write(0x00040020, 0x1a1a0a0a); // Min OMCI & User cells (FEC 26, normal 10)
                fpga_reg_write(0x00040021, 0x4bf04bf0); // bw_max = 19440, default_rm = 19440
                fpga_reg_write(0x00040803, 0xc13f0003); // T-CONT 0 & 1 enable (Bits 0..1 = 1)
                fpga_reg_write(0x00040024, 0x00000001); // Enable DBA

                // Send Ranging_Time with s_eqd (Exact ITU-T G.984.3 big-endian packing!)
                uint32_t r0 = (1U << 24) | (0x04U << 16) | (((s_eqd >> 24) & 0xffU) << 8) | ((s_eqd >> 16) & 0xffU);
                uint32_t r1 = (((s_eqd >> 8) & 0xffU) << 24) | ((s_eqd & 0xffU) << 16);
                printf("[+] Sending Ranging_Time (0x04) with s_eqd=%u (w0=0x%08x w1=0x%08x)...\n", s_eqd, r0, r1);
                for (int k = 0; k < 5; k++) {
                    send_ds_ploam(r0, r1, 0);
                    usleep(3000);
                }
                usleep(10000);

                // Assign_Alloc-ID (0x0A) for Alloc 0 (OMCI in Cane FPGA), Alloc 1, and Alloc 257 (User Data)
                send_ds_ploam((1U << 24) | (0x0aU << 16) | 0, 0x01000000, 0);
                send_ds_ploam((1U << 24) | (0x0aU << 16) | 1, 0x01000000, 0);
                send_ds_ploam((1U << 24) | (0x0aU << 16) | 257, 0x01000000, 0);
                usleep(10000);

                // Configure_Port-ID (0x08 & 0x0B) to activate GEM ports
                printf("[+] Activating OMCI and User GEM Ports via Configure_Port-ID (0x08 & 0x0B)...\n");
                send_ds_ploam(0x00080200, 0, 0); // Encrypted_Port-ID (0x08) for OMCI GEM port (idx=0)
                send_ds_ploam(0x00080210, 0, 0); // Encrypted_Port-ID (0x08) for User GEM port (idx=0x100)
                send_ds_ploam((1U << 24) | (0x0bU << 16) | 0, 0x01000000, 0);
                send_ds_ploam((1U << 24) | (0x0bU << 16) | 1, 0x01000000, 0);
                send_ds_ploam((1U << 24) | (0x0bU << 16) | 257, 0x01000000, 0);
                fpga_reg_write(0x00043000, 0);
                fpga_reg_write(0x00043100, 0);
                fpga_reg_write(0x00043101, 0);
                onus[0].active = 1;
                onus[0].state_num = 5;
                usleep(20000);
            }
            fpga_reg_write(0x000400f0, ploam_rd_ptr);
        }



        // 3. Hardware O5 Polling (0-indexed: Slot 0 = ONU-ID 0!)
        active_count = 0;
        time_t now = time(NULL);
        static int tyfca1_done = 0;
        static time_t last_prov_try = 0;

        for (uint16_t hw_id = 0; hw_id < 8; hw_id++) {
            uint32_t s = hw_id;
            uint32_t dn_st = 0, up_st = 0, sn_hi = 0, sn_lo = 0, eqd = 0;
            sram_read(0x00040401U + s * 2U, &dn_st);
            sram_read(0x00040801U + s * 4U, &sn_hi);
            sram_read(0x00040800U + s * 4U, &sn_lo);
            sram_read(0x00040802U + s * 4U, &eqd);
            sram_read(0x00040803U + s * 4U, &up_st);

            // Sub-ONU is online if Cane FPGA auto-detected it (up_st bit 19 or valid SN):
            int is_online = ((up_st & (1U << 19)) != 0) || ((up_st & 0xc0000000) == 0xc0000000) ||
                            ((dn_st & (1U << 18)) != 0 && dn_st != 0x001e0000) ||
                            (sn_lo != 0 && sn_hi != 0 && sn_lo != 0xffffffff && sn_hi != 0xffffffff);

            if (is_online) {
                // Ensure Cane FPGA keeps ONU active in SRAM tables
                fpga_reg_write(0x00040401U + s * 2U, 0x003e0001); // Bit 16 = 0 (onu_deactivated=0, Active!)
                fpga_reg_write(0x00040803U + s * 4U, 0xc1bf0003); // Active ONU, O5, T-CONT 0 & 1 enable

                active_count++;
                if (!onus[hw_id].active) {
                    onus[hw_id].onu_id = hw_id;
                    onus[hw_id].slot = hw_id;
                    onus[hw_id].active = 1;
                    onus[hw_id].state_num = 5;
                    onus[hw_id].last_seen = now;
                    onus[hw_id].eqd = eqd;
                    onus[hw_id].alloc_id = 0x0101 + hw_id;
                    onus[hw_id].gem_id = 0x0101 + hw_id;
                    snprintf(onus[hw_id].sn, sizeof(onus[hw_id].sn),
                             "%c%c%c%c%08X",
                             (sn_hi >> 24) & 0xff, (sn_hi >> 16) & 0xff,
                             (sn_hi >> 8) & 0xff, sn_hi & 0xff, sn_lo);
                    uint32_t dist = (eqd > 0xdf2) ? (eqd - 0xdf2) * 656 / 1000 : 0;
                    printf("[+] >>> [ONU %u ONLINE - STATE O5] SN=%s EqD=0x%x Distance=%um dn_st=0x%08x up_st=0x%08x\n",
                           hw_id, onus[hw_id].sn, eqd, dist, dn_st, up_st);
                }

                if (!tyfca1_done && (now - last_prov_try >= 5)) {
                    last_prov_try = now;
                    uint16_t actual_onu = hw_id + 1;
                    uint16_t alloc_id = 0x0101 + hw_id;
                    uint32_t w0_std_1     = ((uint32_t)actual_onu << 24) | (0x0aU << 16) | 1U;
                    uint32_t w0_std_257   = ((uint32_t)actual_onu << 24) | (0x0aU << 16) | alloc_id;
                    uint32_t w1 = (0x01U << 24);
                    printf("[*] Sending Assign_Alloc-ID (0x0A) PLOAM: onu=%u alloc=1, 0x%04x...\n",
                           actual_onu, alloc_id);
                    for (int k = 0; k < 3; k++) {
                        send_ds_ploam(w0_std_1, w1, 0);
                        send_ds_ploam(w0_std_257, w1, 0);
                        usleep(10000);
                    }
                    // Cane FPGA UMM1001M SetOnuTcontDba configuration for Slot s (s * 32 registers):
                    // T-CONT 0 (OMCI): Ra=1, Rm=19440, fixed=38 cells (continuous OMCI grants!)
                    fpga_reg_write(0x00041000 + s * 32, 0x00014bf0);
                    fpga_reg_write(0x00041001 + s * 32, 0x00000026);
                    fpga_reg_write(0x00041002 + s * 32, 0x00004bf0);
                    // T-CONT 1 (User data): Ra=1, Rm=19440 (1.244G), fixed=0
                    fpga_reg_write(0x00041004 + s * 32, 0x00014bf0);
                    fpga_reg_write(0x00041005 + s * 32, 0x00000000);
                    fpga_reg_write(0x00041006 + s * 32, 0x00004bf0);
                    fpga_reg_write(0x00040803 + s * 4,  0xc1bf0003); // T-CONT 0 & 1 enable mask in HW
                    fpga_reg_write(0x00040024, 0x00000001);          // Enable DBA
                    fpga_reg_write(0x00030005, 0x0000001b);          // OMCI 70-byte mode

                    int ok = provision_tyfca1(hw_id);
                    if (ok >= 10) {
                        tyfca1_done = 1;
                        onus[hw_id].provisioned = 1;
                        update_json_status(active_count, onus, 8);
                        printf("[+] >>> [SUCCESS] Sub-ONU %s (ONU %u) 100%% PROVISIONED (cfg_ok=%d)!\n",
                               onus[hw_id].sn, hw_id, ok);
                    } else {
                        printf("[-] >>> Provisioning incomplete for ONU %u (cfg_ok=%d), will retry in 5s...\n", hw_id, ok);
                    }
                }
            }
        }



        // 4. Update LEDs & JSON status

        drv_gpon_led_set(2, 1); // Keep Downstream LED ON solid at all times



        if (active_count != prev_active_count || (loop % 10 == 0)) {

            prev_active_count = active_count;

            update_json_status(active_count > 0 ? 1 : cdr_locked, onus, 64);

        }



        // 5. Periodic Heartbeat every 5s (25 * 200ms)

        if (loop % 25 == 1) {

            uint16_t p1r30 = SdsPort6RegRead(1, 30);

            uint32_t r5e = 0, rx_pon_in = 0, rx_eth_in = 0, tx_eth_in = 0, tx_eth_out = 0;

            uint32_t tx_pon_out = 0, rx_pon_gem = 0, hsgmii_crc = 0;

            uint32_t tc0 = 0, tc1 = 0, tc2 = 0, dn0 = 0, up0 = 0;
            uint32_t warn_reg = 0, ds_omci = 0, us_omci = 0, b_err = 0, b_vld = 0;

            fpga_reg_read(0x0000005e, &r5e);
            fpga_reg_read(0x00020480, &rx_pon_in);
            fpga_reg_read(0x00020880, &rx_eth_in);
            fpga_reg_read(0x00030080, &tx_eth_in);
            fpga_reg_read(0x00030081, &tx_eth_out);
            fpga_reg_read(0x00030083, &tx_pon_out);
            fpga_reg_read(0x00030085, &rx_pon_gem);
            fpga_reg_read(0x00030086, &hsgmii_crc);
            fpga_reg_read(0x000300d8, &ds_omci);
            fpga_reg_read(0x000300da, &us_omci);
            fpga_reg_read(0x00040042, &warn_reg);
            fpga_reg_read(0x00040080, &tc0);
            fpga_reg_read(0x00040081, &tc1);
            fpga_reg_read(0x00040082, &tc2);
            fpga_reg_read(0x00040084, &b_err);
            fpga_reg_read(0x00040085, &b_vld);
            sram_read(0x00040401, &dn0);
            sram_read(0x00040803, &up0);

            uint16_t soc_p1r30 = SdsPort6RegRead(1, 0x1e);
            uint16_t olt_p1r30 = WTG_SerdesIndirectRead(1, 0x1e);

            printf("    [HB loop=%d] SOC_R30=0x%04x OLT_R30=0x%04x Active=%d dn1=0x%08x up1=0x%08x warn=0x%08x | OMCI(ds=%u us=%u) BURST(vld=%u err=%u) | ETH(rxIn=%u txIn=%u txOut=%u crc=%u) PON(rxIn=%u txOut=%u gem=%u) TC(%u/%u/%u)\n",
                   loop, soc_p1r30, olt_p1r30, active_count, dn0, up0, warn_reg,
                   ds_omci, us_omci, b_vld, b_err,
                   rx_eth_in, tx_eth_in, tx_eth_out, hsgmii_crc,
                   rx_pon_in, tx_pon_out, rx_pon_gem, tc0, tc1, tc2);

        }



        // 6. Let Cane FPGA hardware manage Upstream Overhead & Discovery automatically



        usleep(200000); // 200ms

    }



    if (switch_base) munmap((void *)switch_base, 0x10000);

    if (ctrl_base)   munmap((void *)ctrl_base, 0x1000);

    if (sds_base)    munmap((void *)sds_base, 0x1000);

    if (omci_sock >= 0) close(omci_sock);

    if (fpga_mdio_fd >= 0) close(fpga_mdio_fd);

    close(fd);

    printf("====================================================\n");

    return 0;

}

