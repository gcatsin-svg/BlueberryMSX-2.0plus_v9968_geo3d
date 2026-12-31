#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <bcm2835.h>

#define VERSION "1.00"
#define FLASH_SIZE 524288u
#define MAX_BANK_SIZE 16384u
#define SECTOR_SIZE 4096u
#define FLASH_TIMEOUT 2

static int ascii16 = 0;
static int konami8 = 0;
static unsigned int rom_capacity = FLASH_SIZE;
static unsigned int capacity_mbit = 4;

static unsigned int bank_size = 8192;
static unsigned int bank_count = 64;
static unsigned int sectors_per_bank = 2;

static uint16_t bank_register = 0x7800;
static uint16_t window_base = 0xa000;
static uint8_t sram_select = 0x40;

static void configure_mapper(int mode, unsigned int mbit)
{
    ascii16 = (mode == 1);
    konami8 = (mode == 2);

    capacity_mbit = mbit;
    rom_capacity = konami8 ? 131072u : mbit * 131072u;

    bank_size = ascii16 ? 16384 : 8192;
    bank_count = rom_capacity / bank_size;
    sectors_per_bank = bank_size / SECTOR_SIZE;

    bank_register = konami8 ? 0xa000 :
                    ascii16 ? 0x7000 : 0x7800;

    window_base = ascii16 ? 0x8000 : 0xa000;

    sram_select = konami8 ? 0x10 : bank_count;
}

extern int setup_io(void);
extern void clear_io(void);
extern int msxread(int slot, unsigned short addr);
extern void msxwrite(int slot, unsigned short addr,
                     unsigned char value);

static int slot = 0;
static unsigned int bus_delay_us = 0;
static int recovery_mode = 0;
static int recovery_captured = 0;
static unsigned int recovery_idle_us = 100000;
unsigned int simplemega_read_delay_us = 0;
unsigned int simplemega_release_delay_us = 0;

void boardSetInt(unsigned int value)
{
    (void)value;
}

static void bus_delay(void)
{
    if (bus_delay_us)
        bcm2835_delayMicroseconds(bus_delay_us);
}

static void wr(uint16_t addr, uint8_t value)
{
    msxwrite(slot, addr, value);
    bus_delay();
}

static uint8_t rd(uint16_t addr)
{
    uint8_t value = msxread(slot, addr) & 0xff;
    bus_delay();
    return value;
}

static void select_bank(unsigned int bank)
{
    wr(bank_register, bank & (bank_count - 1));
}

static void reset_banks(void)
{
    if (konami8) {
        wr(0x6000, 1);
        wr(0x8000, 2);
        wr(0xa000, 3);
    }
    else if (ascii16) {
        wr(0x6000, 0);
        wr(0x7000, 1);
    }
    else {
        wr(0x6000, 0);
        wr(0x6800, 1);
        wr(0x7000, 2);
        wr(0x7800, 3);
    }
}

static void flash_unlock(void)
{
    wr(0x3555, 0xaa);
    wr(0x2aaa, 0x55);
}

static void flash_reset(void)
{
    flash_unlock();
    wr(0x3555, 0xf0);
}

static void flash_autoselect(void)
{
    flash_unlock();
    wr(0x3555, 0x90);
}

static void print_bytes(uint16_t addr, unsigned int size)
{
    for (unsigned int i = 0; i < size; i++) {
        if ((i & 15) == 0)
            printf("\n%04X: ", addr + i);

        printf("%02X ", rd(addr + i));
    }
    printf("\n");
}

static int flash_probe(void)
{
    uint8_t before[32];
    uint8_t maker, device;
    int restored = 1;

    reset_banks();
    flash_reset();

    printf("\n[ROM BEFORE]\n");

    for (unsigned int i = 0; i < sizeof(before); i++)
        before[i] = rd(0x4000 + i);

    print_bytes(0x4000, 32);

    flash_autoselect();

    maker = rd(0x4000);
    device = rd(0x4001);

    printf("\n[AUTOSELECT]\n");
    printf("Manufacturer ID : %02X\n", maker);
    printf("Device ID       : %02X\n", device);

    flash_reset();

    printf("\n[ROM AFTER RESET]\n");
    print_bytes(0x4000, 32);

    for (unsigned int i = 0; i < sizeof(before); i++) {
        if (before[i] != rd(0x4000 + i))
            restored = 0;
    }

    printf("ROM mode restored: %s\n",
           restored ? "OK" : "FAILED");

    if (maker != 0xbf || device != 0xb7) {
        fprintf(stderr, "ABORT: unexpected Flash ID\n");
        return 1;
    }

    if (!restored)
        return 1;

    printf("\nSST39SF040A detected\n");
    printf("Flash capacity: %u bytes\n", FLASH_SIZE);
    printf("Logical ROM capacity: %u bytes\n", rom_capacity);
    printf("Expected banks: %u x %u bytes\n",
           bank_count, bank_size);

    return 0;
}

static int flash_bank_test(void)
{
    if (flash_probe() != 0)
        return 1;

    printf("\n[BANK TEST]\n");

    for (unsigned int bank = 0; bank < bank_count; bank++) {
        uint32_t hash = 2166136261u;
        uint8_t header[8];

        select_bank(bank);

        for (unsigned int i = 0; i < bank_size; i++) {
            uint8_t value = rd(window_base + i);

            if (i < sizeof(header))
                header[i] = value;

            hash ^= value;
            hash *= 16777619u;
        }

        printf("BANK %02X: ", bank);

        for (unsigned int i = 0; i < sizeof(header); i++)
            printf("%02X ", header[i]);

        printf(" HASH=%08X\n", hash);
    }

    reset_banks();
    return 0;
}


static int durable_close(FILE *fp)
{
    int result = 0;

    if (fflush(fp) != 0) {
        perror("fflush");
        result = -1;
    }

    if (fsync(fileno(fp)) != 0) {
        perror("fsync");
        result = -1;
    }

    if (fclose(fp) != 0) {
        perror("fclose");
        result = -1;
    }

    return result;
}

static int flash_dump(const char *filename)
{
    uint8_t buffer[MAX_BANK_SIZE];
    int result = 0;

    if (flash_probe() != 0)
        return 1;

    FILE *fp = fopen(filename, "wbx");

    if (!fp) {
        perror(filename);
        return 1;
    }

    printf("\n[FLASH DUMP]\n");

    for (unsigned int bank = 0; bank < bank_count; bank++) {
        select_bank(bank);

        for (unsigned int i = 0; i < bank_size; i++)
            buffer[i] = rd(window_base + i);

        if (fwrite(buffer, 1, bank_size, fp) != bank_size) {
            perror("fwrite");
            result = 1;
            break;
        }

        printf("\rBANK %02X / %02X", bank, bank_count - 1);
        fflush(stdout);
    }

    printf("\n");

    if (durable_close(fp) != 0) {
        perror("fclose");
        result = 1;
    }

    reset_banks();

    if (result == 0)
        printf("Dump complete: %s (%u bytes)\n",
               filename, rom_capacity);
    else
        fprintf(stderr, "Dump incomplete\n");

    return result;
}


static void sram_read_buffer(uint8_t *buffer)
{
    if (konami8) {
        for (unsigned int page = 0; page < 2; page++) {
            uint8_t value = 0x10 | (page << 5);

            printf("Selecting SRAM page %u: A000H <- %02XH\n",
                   page, value);

            wr(0xa000, value);

            for (unsigned int i = 0; i < 4096; i++)
                buffer[page * 4096 + i] = rd(0xb000 + i);
        }
    }
    else {
        printf("Selecting SRAM: %04XH <- %02XH\n",
               bank_register, sram_select);

        wr(bank_register, sram_select);

        for (unsigned int i = 0; i < 8192; i++)
            buffer[i] = rd(window_base + i);
    }

    reset_banks();
    printf("SRAM selection released\n");
}



extern void msxbus_hardware_reset(void);
extern int msxbus_reinitialize(void);
extern int msxbus_library_reinitialize(void);

static int preflight_check(void);

static int sram_all_ff_diagnostic(void)
{
    uint8_t sample[8192];

    static const char *const stages[] = {
        "IDLE 600ms",
        "FLASH PROBE",
        "HARDWARE RESET",
        "GPIO REINITIALIZE",
        "BCM2835 REINITIALIZE"
    };

    printf("\n[SRAM ALL-FF DIAGNOSTIC]\n");
    printf("Both initial reads returned all FF.\n");

    for (unsigned int stage = 0; stage < 5; stage++) {
        unsigned int non_ff = 0;
        unsigned int first = 0;

        printf("\n[SRAM DIAG %u/5: %s]\n",
               stage + 1, stages[stage]);
        fflush(stdout);

        switch (stage) {
        case 0:
            bcm2835_delay(600);
            break;

        case 1:
            if (flash_probe() != 0)
                goto failed;
            break;

        case 2:
            msxbus_hardware_reset();
            break;

        case 3:
            if (msxbus_reinitialize() != 0)
                goto failed;
            break;

        case 4:
            if (msxbus_library_reinitialize() != 0)
                goto failed;
            break;
        }

        if (stage >= 2) {
            printf("Recovery wait: 600 ms\n");
            bcm2835_delay(600);

            if (preflight_check() != 0)
                goto failed;

            if (flash_probe() != 0)
                goto failed;
        }

        sram_read_buffer(sample);

        for (unsigned int i = 0;
             i < sizeof(sample); i++) {
            if (sample[i] != 0xff) {
                if (non_ff == 0)
                    first = i;

                non_ff++;
            }
        }

        printf("Non-FF bytes: %u\n", non_ff);

        if (non_ff != 0) {
            printf("First non-FF: offset=%04X value=%02X\n",
                   first, sample[first]);

            fprintf(stderr,
                    "SRAM DATA CHANGED AT STAGE %u: %s\n"
                    "Initial all-FF data is unreliable.\n"
                    "No output file created.\n",
                    stage + 1, stages[stage]);

            return 1;
        }

        printf("SRAM remains all FF\n");
    }

    fprintf(stderr,
            "WARNING: SRAM remains all FF after all diagnostics.\n"
            "Blank SRAM and persistent read failure "
            "cannot be distinguished.\n"
            "Saving unconfirmed all-FF data.\n");

    return 0;

failed:
    fprintf(stderr,
            "SRAM RECOVERY DIAGNOSTIC FAILED\n"
            "No output file created.\n");

    return 1;
}


static int sram_dump(const char *filename)
{
    uint8_t buffer[8192];
    uint8_t verify[8192];
    unsigned int ff = 0;
    unsigned int zero = 0;
    unsigned int mismatches = 0;
    int result = 0;

    if (flash_probe() != 0)
        return 1;

    printf("\n[SRAM DUMP]\n");

    printf("SRAM read pass 1/2\n");
    sram_read_buffer(buffer);

    printf("SRAM verification interval: 100 ms\n");
    bcm2835_delay(100);

    printf("SRAM read pass 2/2\n");
    sram_read_buffer(verify);

    printf("\n[SRAM VERIFY]\n");

    for (unsigned int i = 0; i < sizeof(buffer); i++) {
        if (buffer[i] != verify[i]) {
            if (mismatches == 0) {
                fprintf(stderr,
                        "First mismatch at SRAM offset %04XH: "
                        "%02X != %02X\n",
                        i, buffer[i], verify[i]);
            }

            mismatches++;
        }
    }

    printf("Compared bytes: %u\n",
           (unsigned int)sizeof(buffer));
    printf("Mismatch bytes: %u\n", mismatches);

    if (mismatches != 0) {
        fprintf(stderr,
                "SRAM VERIFY FAILED\n"
                "No output file created.\n"
                "DO NOT RETRY AUTOMATICALLY.\n");
        return 1;
    }

    printf("SRAM VERIFY: PASS\n");

    for (unsigned int i = 0; i < sizeof(buffer); i++) {
        if (buffer[i] == 0xff)
            ff++;

        if (buffer[i] == 0x00)
            zero++;
    }

    if (ff == sizeof(buffer)) {
        if (sram_all_ff_diagnostic() != 0)
            return 1;
    }

    FILE *fp = fopen(filename, "wbx");

    if (!fp) {
        perror(filename);
        return 1;
    }

    if (fwrite(buffer, 1, sizeof(buffer), fp)
            != sizeof(buffer)) {
        perror("fwrite");
        result = 1;
    }

    if (durable_close(fp) != 0) {
        perror("fclose");
        result = 1;
    }

    if (result != 0) {
        if (remove(filename) != 0)
            perror("remove incomplete SRAM dump");

        return result;
    }

    printf("\n[SRAM FIRST 32 BYTES]\n");

    for (unsigned int i = 0; i < 32; i++) {
        if ((i & 15) == 0)
            printf("\n%04X: ",
                   (konami8 ? 0xb000 : window_base) + i);

        printf("%02X ", buffer[i]);
    }

    printf("\n\n");
    printf("FF bytes: %u\n", ff);
    printf("00 bytes: %u\n", zero);

    printf("SRAM dump complete: %s (8192 bytes)\n",
           filename);

    return 0;
}


static int flash_timeout(const char *operation,
                         uint16_t addr)
{
    fprintf(stderr,
            "\n%s TIMEOUT at %04XH\n", operation, addr);
    fprintf(stderr,
            "Flash completion could not be confirmed.\n"
            "No further Flash commands will be issued.\n"
            "DO NOT RETRY AUTOMATICALLY.\n"
            "Allow Flash operation to finish before power cycling.\n"
            "Inspect Flash contents before retrying.\n");

    return FLASH_TIMEOUT;
}


/*
 * SST39SF040A DQ6 toggle-bit completion polling.
 *
 * Require five consecutive reads with stable DQ6.
 * Verify the last two bytes only after DQ6 is stable.
 *
 * Return:
 *   0             completed and verified
 *   1             stable DQ6 but unexpected data
 *   FLASH_TIMEOUT completion not confirmed
 */
static int flash_wait_verified(const char *operation,
                               uint16_t addr,
                               uint8_t expected,
                               unsigned int retries,
                               unsigned int delay_us)
{
    for (unsigned int i = 0; i < retries; i++) {
        uint8_t a = rd(addr);
        uint8_t b = rd(addr);
        uint8_t c = rd(addr);
        uint8_t d = rd(addr);
        uint8_t e = rd(addr);

        unsigned int toggle =
            (a ^ b) | (b ^ c) | (c ^ d) | (d ^ e);

        if (toggle & 0x40) {
            usleep(delay_us);
            continue;
        }

        if (d == expected && e == expected)
            return 0;

        fprintf(stderr,
                "%s VERIFY FAILED at %04XH: "
                "expected=%02X actual=%02X/%02X\n",
                operation, addr, expected, d, e);

        return 1;
    }

    return flash_timeout(operation, addr);
}


static int flash_test_program(void)
{
    const unsigned int bank = bank_count - 1;
    const uint16_t addr = 0xbfff;
    const uint8_t value = 0xa5;
    uint8_t actual = 0xff;
    int result = 1;

    if (flash_probe() != 0)
        return 1;

    select_bank(bank);

    printf("\n[ONE BYTE PROGRAM TEST]\n");
    printf("Flash address: %06XH\n",
           rom_capacity - 1);
    printf("Bank: %02X\n", bank);
    printf("MSX address: %04X\n", addr);

    /* Confirm the entire target sector is erased. */
    for (unsigned int i = 0; i < 4096; i++) {
        if (rd(0xb000 + i) != 0xff) {
            fprintf(stderr,
                    "ABORT: target sector is not empty\n");
            reset_banks();
            return 1;
        }
    }

    printf("Target sector blank check: OK\n");
    printf("Before: %02X\n", rd(addr));
    printf("Programming: %02X\n", value);

    flash_unlock();
    wr(0x3555, 0xa0);
    wr(addr, value);

    result = flash_wait_verified("PROGRAM", addr,
                                 value, 1000, 100);

    if (result != 0)
        return result;

    flash_reset();
    select_bank(bank);

    actual = rd(addr);

    printf("After: %02X\n", actual);

    if (actual != value)
        result = 1;

    /* Confirm all other bytes in the sector. */
    for (unsigned int i = 0; i < 4095; i++) {
        if (rd(0xb000 + i) != 0xff) {
            fprintf(stderr,
                    "Unexpected change at %04X\n",
                    0xb000 + i);
            result = 1;
            break;
        }
    }

    reset_banks();

    printf("PROGRAM TEST: %s\n",
           result == 0 ? "OK" : "FAILED");

    return result;
}


static int flash_test_erase(void)
{
    const unsigned int bank = bank_count - 1;
    const uint16_t addr = 0xb000;
    int result = 1;

    if (flash_probe() != 0)
        return 1;

    select_bank(bank);

    printf("\n[SECTOR ERASE TEST]\n");
    printf("Sector: %u\n",
           rom_capacity / SECTOR_SIZE - 1);
    printf("Flash address: %06XH - %06XH\n",
           rom_capacity - SECTOR_SIZE,
           rom_capacity - 1);
    printf("Bank: %02X\n", bank);
    printf("MSX address: B000H - BFFFH\n");

    /* Require exactly the expected test pattern. */
    for (unsigned int i = 0; i < 4096; i++) {
        uint8_t expected = (i == 4095) ? 0xa5 : 0xff;
        uint8_t actual = rd(addr + i);

        if (actual != expected) {
            fprintf(stderr,
                    "ABORT: unexpected data at %04X: %02X\n",
                    addr + i, actual);
            reset_banks();
            return 1;
        }
    }

    printf("Target sector precheck: OK\n");
    printf("Before: %02X\n", rd(0xbfff));
    printf("Erasing sector %u...\n",
           rom_capacity / SECTOR_SIZE - 1);

    flash_unlock();
    wr(0x3555, 0x80);
    flash_unlock();
    wr(addr, 0x30);

    /* Allow sector erase to complete. */
    usleep(100000);

    result = flash_wait_verified("ERASE", 0xbfff,
                                 0xff, 2000, 1000);

    if (result != 0)
        return result;

    flash_reset();
    select_bank(bank);

    printf("After: %02X\n", rd(0xbfff));

    unsigned int errors = 0;

    for (unsigned int i = 0; i < 4096; i++) {
        if (rd(addr + i) != 0xff)
            errors++;
    }

    printf("Non-FF bytes: %u\n", errors);

    reset_banks();

    printf("SECTOR ERASE TEST: %s\n",
           errors == 0 ? "OK" : "FAILED");

    return errors != 0;
}


static uint8_t rom_image[FLASH_SIZE];

static int load_rom_image(const char *filename)
{
    FILE *fp = fopen(filename, "rb");

    if (!fp) {
        perror(filename);
        return 1;
    }

    memset(rom_image, 0xff, sizeof(rom_image));

    size_t size = fread(rom_image, 1,
                        rom_capacity, fp);

    if (ferror(fp)) {
        perror("fread");
        fclose(fp);
        return 1;
    }

    if (size == 0 || fgetc(fp) != EOF || ferror(fp)) {
        fprintf(stderr,
                "Invalid ROM size (1-%u bytes required)\n",
                rom_capacity);
        fclose(fp);
        return 1;
    }

    fclose(fp);

    printf("\n[ROM IMAGE]\n");
    printf("File: %s\n", filename);
    printf("ROM size: %zu bytes\n", size);
    printf("FF padding: %zu bytes\n",
           rom_capacity - size);

    return 0;
}

static int flash_plan(const char *filename)
{
    unsigned int skip = 0;
    unsigned int program = 0;
    unsigned int erase = 0;
    unsigned int changed_total = 0;
    unsigned int program_total = 0;

    if (load_rom_image(filename) != 0)
        return 1;

    if (flash_probe() != 0)
        return 1;

    printf("\n[FLASH WRITE PLAN]\n");

    for (unsigned int sector = 0;
         sector < rom_capacity / SECTOR_SIZE; sector++) {

        unsigned int bank = sector / sectors_per_bank;
        unsigned int offset = sector * 4096;
        uint16_t addr = window_base +
            (sector % sectors_per_bank) * SECTOR_SIZE;

        unsigned int changed = 0;
        unsigned int non_ff = 0;
        int need_erase = 0;

        select_bank(bank);

        for (unsigned int i = 0; i < 4096; i++) {
            uint8_t old = rd(addr + i);
            uint8_t new = rom_image[offset + i];

            if (new != 0xff)
                non_ff++;

            if (old != 0xff)
                need_erase = 1;

            if (old != new)
                changed++;
        }

        changed_total += changed;

        if (changed == 0) {
            skip++;
            continue;
        }

        if (need_erase) {
            erase++;
            program_total += non_ff;

            printf("Sector %03u  %06X  ERASE+PROGRAM"
                   "  changed=%u  program=%u\n",
                   sector, offset, changed, non_ff);
        }
        else {
            program++;
            program_total += changed;

            printf("Sector %03u  %06X  PROGRAM"
                   "  changed=%u\n",
                   sector, offset, changed);
        }
    }

    reset_banks();

    printf("\n[PLAN SUMMARY]\n");
    printf("Total sectors       : %u\n",
           rom_capacity / SECTOR_SIZE);
    printf("Skip sectors        : %u\n", skip);
    printf("Program sectors     : %u\n", program);
    printf("Erase sectors       : %u\n", erase);
    printf("Changed bytes       : %u\n", changed_total);
    printf("Bytes to program    : %u\n", program_total);
    printf("PLAN COMPLETE - NO DATA MODIFIED\n");

    return 0;
}

static int flash_verify_loaded(void)
{
    unsigned int errors = 0;

    if (flash_probe() != 0)
        return 1;

    printf("\n[FLASH VERIFY]\n");

    for (unsigned int bank = 0;
         bank < bank_count; bank++) {

        select_bank(bank);

        for (unsigned int i = 0; i < bank_size; i++) {
            unsigned int offset = bank * bank_size + i;
            uint8_t actual = rd(window_base + i);
            uint8_t expected = rom_image[offset];

            if (actual != expected) {
                if (errors < 32) {
                    printf("%06X: expected=%02X"
                           " actual=%02X\n",
                           offset, expected, actual);
                }

                errors++;
            }
        }
    }

    reset_banks();

    printf("Verified bytes: %u\n", rom_capacity);
    printf("Mismatch bytes: %u\n", errors);
    printf("VERIFY: %s\n",
           errors == 0 ? "OK" : "FAILED");

    return errors != 0;
}


static int flash_verify(const char *filename)
{
    if (load_rom_image(filename) != 0)
        return 1;

    return flash_verify_loaded();
}


static int program_byte(unsigned int bank,
                        uint16_t addr, uint8_t value)
{
    flash_unlock();
    wr(0x3555, 0xa0);
    wr(addr, value);

    /* KONAMI8 data writes may also update Bank4Reg. */
    if (konami8 && addr >= 0xa000 && addr < 0xb000)
        select_bank(bank);

    return flash_wait_verified("PROGRAM", addr,
                               value, 1000, 100);
}

static int erase_sector(unsigned int bank, uint16_t addr)
{
    flash_unlock();
    wr(0x3555, 0x80);
    flash_unlock();
    wr(addr, 0x30);

    /* KONAMI8 erase command may select SRAM. */
    if (konami8 && addr >= 0xa000 && addr < 0xb000)
        select_bank(bank);

    usleep(100000);

    int result = flash_wait_verified("SECTOR ERASE", addr,
                                     0xff, 2000, 1000);

    if (result != 0)
        return result;

    unsigned int errors = 0;

    for (unsigned int i = 0; i < 4096; i++) {
        if (rd(addr + i) != 0xff)
            errors++;
    }

    if (errors != 0) {
        fprintf(stderr,
                "SECTOR ERASE VERIFY FAILED at %04XH: "
                "%u non-FF bytes\n",
                addr, errors);
        return 1;
    }

    return 0;
}

static int flash_write(const char *filename)
{
    uint8_t current[4096];
    int failure = 1;

    unsigned int skipped = 0;
    unsigned int erased = 0;
    unsigned int programmed = 0;
    unsigned int written_bytes = 0;

    if (load_rom_image(filename) != 0)
        return 1;

    if (flash_probe() != 0)
        return 1;

    printf("\n[FLASH WRITE]\n");

    for (unsigned int sector = 0;
         sector < rom_capacity / SECTOR_SIZE; sector++) {

        unsigned int bank = sector / sectors_per_bank;
        unsigned int offset = sector * 4096;
        uint16_t addr = window_base +
            (sector % sectors_per_bank) * SECTOR_SIZE;

        unsigned int changed = 0;
        unsigned int count = 0;
        int need_erase = 0;

        select_bank(bank);

        for (unsigned int i = 0; i < 4096; i++) {
            current[i] = rd(addr + i);

            uint8_t target = rom_image[offset + i];

            if (current[i] != 0xff)
                need_erase = 1;

            if (current[i] != target)
                changed++;
        }

        if (changed == 0) {
            skipped++;
            continue;
        }

        printf("Sector %03u  %06X  %s",
               sector, offset,
               need_erase ? "ERASE+PROGRAM" : "PROGRAM");

        fflush(stdout);

        if (need_erase) {
            int status = erase_sector(bank, addr);

            if (status != 0) {
                failure = status;
                goto failed;
            }

            memset(current, 0xff, sizeof(current));
            erased++;
        }
        else {
            programmed++;
        }

        for (unsigned int i = 0; i < 4096; i++) {
            uint8_t target = rom_image[offset + i];

            if (current[i] == target)
                continue;

            int status = program_byte(bank, addr + i, target);

            if (status != 0) {
                failure = status;
                fprintf(stderr,
                        "Flash offset: %06X\n",
                        offset + i);
                goto failed;
            }

            count++;
            written_bytes++;
        }

        for (unsigned int i = 0; i < 4096; i++) {
            uint8_t actual = rd(addr + i);

            if (actual != rom_image[offset + i]) {
                fprintf(stderr,
                        "\nVERIFY ERROR at %06X"
                        " expected=%02X actual=%02X\n",
                        offset + i,
                        rom_image[offset + i],
                        actual);
                goto failed;
            }
        }

        printf("  bytes=%u  OK\n", count);
    }

    reset_banks();

    printf("\n[WRITE SUMMARY]\n");
    printf("Skip sectors        : %u\n", skipped);
    printf("Program sectors     : %u\n", programmed);
    printf("Erase sectors       : %u\n", erased);
    printf("Programmed bytes    : %u\n", written_bytes);

    printf("\n[FINAL FULL VERIFY]\n");

    return flash_verify_loaded();

failed:
    if (failure != FLASH_TIMEOUT)
        reset_banks();

    fprintf(stderr,
            "\nWRITE ABORTED - DO NOT RETRY AUTOMATICALLY\n");
    return failure;
}


static int flash_test_overlap(void)
{
    const unsigned int bank = 0x0f;
    const uint16_t addr = 0xafff;
    const uint8_t value = 0xb5;
    uint8_t before[4096];
    unsigned int errors = 0;
    int result;

    if (!konami8)
        return 1;

    if (flash_probe() != 0)
        return 1;

    select_bank(bank);

    printf("\n[KONAMI8 OVERLAP PROGRAM TEST]\n");
    printf("Flash address: 01EFFFH\n");
    printf("Bank: %02X\n", bank);
    printf("MSX address: %04X\n", addr);

    for (unsigned int i = 0; i < sizeof(before); i++)
        before[i] = rd(0xa000 + i);

    for (unsigned int i = 0; i < sizeof(before); i++) {
        if (before[i] != 0xff) {
            fprintf(stderr,
                    "ABORT: target sector is not empty\n");
            reset_banks();
            return 1;
        }
    }

    printf("Before: %02X\n", before[4095]);
    printf("Programming: %02X\n", value);

    flash_unlock();
    wr(0x3555, 0xa0);
    wr(addr, value);

    /* Restore the bank changed by the data write. */
    select_bank(bank);

    printf("Bank reselected: %02X\n", bank);

    result = flash_wait_verified("OVERLAP PROGRAM", addr,
                                 value, 1000, 100);

    if (result != 0)
        return result;

    printf("After: %02X\n", rd(addr));

    for (unsigned int i = 0; i < sizeof(before); i++) {
        uint8_t expected =
            (i == 4095) ? value : before[i];

        if (rd(0xa000 + i) != expected)
            errors++;
    }

    reset_banks();

    printf("Mismatch bytes: %u\n", errors);
    printf("OVERLAP PROGRAM TEST: %s\n",
           errors == 0 ? "OK" : "FAILED");

    return errors != 0;
}

static int sram_test(void)
{
    static const uint8_t values[] = {
        0x00, 0x07, 0x08, 0x09,
        0x0f, 0x10, 0x20, 0x40, 0x80
    };

    uint8_t buffer[8192];

    if (!ascii16) {
        fprintf(stderr, "ASCII16 mode required\n");
        return 1;
    }

    if (flash_probe() != 0)
        return 1;

    printf("\n[SRAM SELECTION TEST]\n");

    for (unsigned int n = 0; n < sizeof(values); n++) {
        unsigned int ff = 0;
        unsigned int zero = 0;
        uint32_t hash = 2166136261u;

        wr(0x7000, values[n]);

        for (unsigned int i = 0; i < sizeof(buffer); i++) {
            buffer[i] = rd(0x8000 + i);

            if (buffer[i] == 0xff)
                ff++;

            if (buffer[i] == 0x00)
                zero++;

            hash ^= buffer[i];
            hash *= 16777619u;
        }

        printf("7000H <- %02XH : ", values[n]);

        for (unsigned int i = 0; i < 8; i++)
            printf("%02X ", buffer[i]);

        printf(" HASH=%08X FF=%u ZERO=%u\n",
               (unsigned int)hash, ff, zero);
    }

    reset_banks();

    printf("SRAM selection released\n");

    return 0;
}

static void capacity_read(uint8_t value, uint8_t *buffer)
{
    wr(bank_register, value);

    for (unsigned int i = 0; i < 8192; i++)
        buffer[i] = rd(window_base + i);
}

static int capacity_test(void)
{
    static uint8_t sram[8192];
    static uint8_t rom[8192];
    static uint8_t buffer[8192];
    static uint8_t repeat[8192];

    unsigned int boundary = ascii16 ? 8 : 16;
    unsigned int mask = ascii16 ? 0x1f : 0x3f;

    uint16_t ref_register = ascii16 ? 0x6000 : 0x7000;
    uint16_t ref_window = ascii16 ? 0x4000 : 0x8000;

    unsigned int candidates = 7;
    unsigned int detected = 0;
    int stable = 1;

    if (konami8) {
        fprintf(stderr,
                "Capacity test requires ASCII8 or ASCII16\n");
        return 1;
    }

    reset_banks();

    printf("\n[CAPACITY SWITCH TEST V2]\n");

    capacity_read(0x80, sram);
    capacity_read(0x80, repeat);

    if (memcmp(sram, repeat, sizeof(sram)) != 0)
        stable = 0;

    for (unsigned int value = 0;
         value <= boundary * 4 + 1;
         value++) {

        int rom_match;
        int sram_match;
        const char *state;

        /*
         * Read the corresponding physical ROM bank
         * through a window unaffected by SRAM selection.
         */
        wr(ref_register, value & mask);

        for (unsigned int i = 0; i < sizeof(rom); i++)
            rom[i] = rd(ref_window + i);

        for (unsigned int i = 0; i < sizeof(repeat); i++)
            repeat[i] = rd(ref_window + i);

        if (memcmp(rom, repeat, sizeof(rom)) != 0)
            stable = 0;

        capacity_read(value, buffer);
        capacity_read(value, repeat);

        if (memcmp(buffer, repeat, sizeof(buffer)) != 0)
            stable = 0;

        rom_match =
            memcmp(buffer, rom, sizeof(buffer)) == 0;

        sram_match =
            memcmp(buffer, sram, sizeof(buffer)) == 0;

        if (rom_match && sram_match)
            state = "AMBIGUOUS";
        else if (rom_match)
            state = "ROM";
        else if (sram_match)
            state = "SRAM";
        else {
            state = "INVALID";
            stable = 0;
        }

        for (unsigned int c = 0; c < 3; c++) {
            int expected_sram =
                value >= (boundary << c);

            if (expected_sram && !sram_match)
                candidates &= ~(1u << c);

            if (!expected_sram && !rom_match)
                candidates &= ~(1u << c);
        }

        printf("%04XH <- %02XH : %-10s "
               "candidates=%c%c%c\n",
               bank_register, value, state,
               candidates & 1 ? '1' : '-',
               candidates & 2 ? '2' : '-',
               candidates & 4 ? '4' : '-');
    }

    capacity_read(0x80, repeat);

    if (memcmp(sram, repeat, sizeof(sram)) != 0)
        stable = 0;

    reset_banks();

    if (candidates == 1)
        detected = 1;
    else if (candidates == 2)
        detected = 2;
    else if (candidates == 4)
        detected = 4;

    printf("\nRequested capacity: %uMbit\n",
           capacity_mbit);

    printf("Read stability: %s\n",
           stable ? "OK" : "FAILED");

    if (!stable || detected == 0) {
        printf("Detected capacity: UNKNOWN\n");
        printf("Capacity check: UNKNOWN\n");
        return 1;
    }

    printf("Detected capacity: %uMbit (inferred)\n",
           detected);

    if (detected != capacity_mbit) {
        printf("Capacity check: MISMATCH\n");
        return 1;
    }

    printf("Capacity check: MATCH\n");
    return 0;
}

/*
 * Mapper-independent diagnostic.
 *
 * Only write to 6000H-7FFFH.
 * Never issue Flash commands before identifying the mapper.
 */
static void mapper_safe_banks(void)
{
    wr(0x6000, 0);
    wr(0x6800, 0);
    wr(0x7000, 0);
    wr(0x7800, 0);
}

static void mapper_read_windows(uint8_t buffer[4][8192])
{
    for (unsigned int w = 0; w < 4; w++) {
        uint16_t base = 0x4000 + w * 0x2000;

        for (unsigned int i = 0; i < 8192; i++)
            buffer[w][i] = rd(base + i);
    }
}

static int mapper_test(void)
{
    static const uint16_t registers[] = {
        0x6000, 0x6800, 0x7000, 0x7800
    };

    static const char *names[] = {
        "ASCII8", "ASCII16", "KONAMI8"
    };

    static const unsigned int expected[3][4] = {
        { 1, 2, 4, 8 },
        { 3, 0, 12, 0 },
        { 2, 2, 0, 0 }
    };

    static uint8_t reference[4][8192];
    static uint8_t buffer[4][8192];
    static uint8_t repeat[4][8192];

    unsigned int observed[4] = { 0, 0, 0, 0 };
    unsigned int candidates = 0;
    int detected = -1;
    int stable = 1;

    int requested = konami8 ? 2 : ascii16 ? 1 : 0;

    printf("\n[MAPPER SWITCH TEST]\n");
    printf("REG     4000 6000 8000 A000\n");

    mapper_safe_banks();

    for (unsigned int r = 0; r < 4; r++) {
        mapper_safe_banks();

        mapper_read_windows(reference);
        mapper_read_windows(repeat);

        if (memcmp(reference, repeat,
                   sizeof(reference)) != 0)
            stable = 0;

        /*
         * Values 1-7 never select SRAM in any
         * supported ASCII capacity.
         */
        for (unsigned int bank = 1; bank <= 7; bank++) {
            wr(registers[r], bank);

            mapper_read_windows(buffer);
            mapper_read_windows(repeat);

            if (memcmp(buffer, repeat,
                       sizeof(buffer)) != 0)
                stable = 0;

            for (unsigned int w = 0; w < 4; w++) {
                if (memcmp(reference[w], buffer[w],
                           sizeof(buffer[w])) != 0)
                    observed[r] |= 1u << w;
            }
        }

        mapper_safe_banks();
        mapper_read_windows(repeat);

        if (memcmp(reference, repeat,
                   sizeof(reference)) != 0)
            stable = 0;

        printf("%04XH   ", registers[r]);

        for (unsigned int w = 0; w < 4; w++)
            printf("%-5s",
                   (observed[r] & (1u << w)) ?
                       "CHG" : "-");

        printf("\n");
    }

    mapper_safe_banks();

    for (unsigned int m = 0; m < 3; m++) {
        int match = 1;

        for (unsigned int r = 0; r < 4; r++) {
            if (observed[r] != expected[m][r])
                match = 0;
        }

        if (match) {
            detected = m;
            candidates++;
        }
    }

    printf("\nRequested mapper: %s\n", names[requested]);
    printf("Read stability: %s\n", stable ? "OK" : "FAILED");

    if (!stable || candidates != 1) {
        printf("Detected mapper: UNKNOWN\n");
        printf("Mapper check: UNKNOWN\n");
        return 1;
    }

    printf("Detected mapper: %s (inferred)\n",
           names[detected]);

    if (detected != requested) {
        printf("Mapper check: MISMATCH\n");
        return 1;
    }

    printf("Mapper check: MATCH\n");
    return 0;
}

static int id_test(void)
{
    static const uint16_t registers[] = {
        0x6000, 0x6800, 0x7000, 0x7800
    };

    static const uint16_t windows[] = {
        0x4000, 0x6000, 0x8000, 0xa000
    };

    uint8_t before[4][16];
    int errors = 0;

    if (mapper_test() != 0)
        return 1;

    if (flash_probe() != 0)
        return 1;

    reset_banks();

    for (unsigned int w = 0; w < 4; w++)
        for (unsigned int i = 0; i < 16; i++)
            before[w][i] = rd(windows[w] + i);

    printf("\n[AUTOSELECT BANK TEST]\n");

    flash_autoselect();

    for (unsigned int r = 0; r < 4; r++) {
        mapper_safe_banks();

        for (unsigned int bank = 0; bank < 8; bank++) {
            wr(registers[r], bank);

            printf("%04XH <- %02XH :", registers[r], bank);

            for (unsigned int w = 0; w < 4; w++) {
                uint8_t a = rd(windows[w]);
                uint8_t b = rd(windows[w] + 1);

                printf(" %04X=%02X/%02X",
                       windows[w], a, b);
            }

            printf("\n");
        }
    }

    printf("\n[AUTOSELECT SRAM SWITCH TEST]\n");

    for (unsigned int r = 2; r < 4; r++) {
        static const uint8_t values[] = {
            0x00, 0x07, 0x08, 0x0f, 0x10,
            0x1f, 0x20, 0x3f, 0x40, 0x80
        };

        for (unsigned int n = 0; n < sizeof(values); n++) {
            mapper_safe_banks();

            wr(registers[r], values[n]);

            printf("%04XH <- %02XH :",
                   registers[r], values[n]);

            for (unsigned int w = 0; w < 4; w++) {
                printf(" %04X=", windows[w]);

                for (unsigned int i = 0; i < 8; i++)
                    printf("%02X", rd(windows[w] + i));
            }

            printf("\n");

            /* Release SRAM before any Flash command. */
            mapper_safe_banks();
        }
    }

    mapper_safe_banks();
    flash_reset();
    reset_banks();

    for (unsigned int w = 0; w < 4; w++)
        for (unsigned int i = 0; i < 16; i++)
            if (before[w][i] != rd(windows[w] + i))
                errors++;

    printf("\nROM restoration mismatch: %d\n", errors);
    printf("ID TEST: %s\n", errors ? "FAILED" : "OK");

    return errors != 0;
}



#define DETECT_SAMPLE 64

static void detect_report(const char *phase,
                          const char *kind,
                          uint16_t reg,
                          uint8_t value,
                          uint16_t addr,
                          uint8_t expected,
                          uint8_t actual)
{
    fprintf(stderr,
            "\n[DETECT DIAG] phase=%s kind=%s "
            "reg=%04X value=%02X addr=%04X "
            "expected=%02X actual=%02X xor=%02X\n",
            phase, kind, reg, value, addr,
            expected, actual, expected ^ actual);
}

static int detect_compare(const char *phase,
                          const char *kind,
                          uint16_t reg,
                          uint8_t value,
                          uint16_t addr,
                          const uint8_t *expected,
                          const uint8_t *actual)
{
    for (unsigned int i = 0; i < DETECT_SAMPLE; i++) {
        if (expected[i] != actual[i]) {
            detect_report(phase, kind, reg, value,
                          addr + i, expected[i], actual[i]);
            return 1;
        }
    }

    return 0;
}


static uint64_t recovery_now_us(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000000u +
           (uint64_t)ts.tv_nsec / 1000u;
}

static void recovery_probe(uint16_t addr,
                           uint8_t expected,
                           uint8_t actual)
{
    uint64_t start = recovery_now_us();
    uint64_t elapsed = 0;
    unsigned int reads = 0;
    unsigned int consecutive = 0;
    int recovered = 0;
    uint8_t first = actual;
    uint8_t last = actual;

    recovery_captured = 1;

    if (recovery_mode == 2)
        bcm2835_delayMicroseconds(recovery_idle_us);

    do {
        last = rd(addr);
        reads++;

        if (reads == 1)
            first = last;

        if (last == expected)
            consecutive++;
        else
            consecutive = 0;

        elapsed = recovery_now_us() - start;

        if (consecutive >= 8) {
            recovered = 1;
            break;
        }

        if (recovery_mode == 2 && reads >= 8)
            break;

    } while (recovery_mode == 2 ||
             elapsed < 100000);

    printf("\n[SRAM RECOVERY PROBE]\n");
    printf("Mode: %s\n",
           recovery_mode == 1 ? "POLL" : "IDLE");
    printf("Address: %04X\n", addr);
    printf("Expected: %02X\n", expected);
    printf("Initial: %02X\n", actual);
    printf("Final: %02X\n", last);
    printf("Elapsed: %llu us\n",
           (unsigned long long)elapsed);
    printf("Read count: %u\n", reads);
    printf("Consecutive matches: %u\n", consecutive);

    if (recovery_mode == 2) {
        printf("Idle wait: %u us\n", recovery_idle_us);
        printf("First read after idle: %02X\n", first);
        printf("First read match: %s\n",
               first == expected ? "YES" : "NO");
    }

    printf("Recovery: %s\n",
           recovered ? "YES" : "NO");
    printf("[END SRAM RECOVERY PROBE]\n");
}

static int detect_read(const char *phase,
                       uint16_t reg,
                       uint8_t value,
                       uint16_t addr,
                       uint8_t *buf)
{
    for (unsigned int i = 0; i < DETECT_SAMPLE; i++) {
        buf[i] = rd(addr + i);

        if (recovery_mode && !recovery_captured &&
            ascii16 && capacity_mbit == 4 &&
            strcmp(phase, "NORMAL") == 0 &&
            reg == 0x7000 &&
            (value == 0x20 ||
             value == 0x40 ||
             value == 0x80) &&
            (addr == 0x8000 || addr == 0xa000) &&
            i == 0 && buf[i] != 0xa2) {

            recovery_probe(addr, 0xa2, buf[i]);
        }
    }

    for (unsigned int i = 0; i < DETECT_SAMPLE; i++) {
        uint8_t actual = rd(addr + i);

        if (buf[i] != actual) {
            detect_report(phase, "REPEAT_READ",
                          reg, value, addr + i,
                          buf[i], actual);
            return 1;
        }
    }

    return 0;
}


static int detect_konami8(void)
{
    static const uint8_t values[] = {
        0x03, 0x10, 0x30, 0x03
    };

    uint8_t normal[4][DETECT_SAMPLE];
    uint8_t id[4][DETECT_SAMPLE];
    uint8_t check[DETECT_SAMPLE];
    uint8_t reference[DETECT_SAMPLE];

    int errors = 0;

    printf("\n[KONAMI8 POSITIVE DETECT TEST]\n");

    mapper_safe_banks();
    flash_reset();

    for (unsigned int n = 0; n < 4; n++) {
        mapper_safe_banks();
        wr(0xa000, values[n]);

        errors += detect_read("KONAMI_NORMAL",
                              0xa000, values[n],
                              0xb000, normal[n]);
    }

    errors += detect_compare("KONAMI_NORMAL",
                             "BANK_RESTORE",
                             0xa000, 0x03, 0xb000,
                             normal[0], normal[3]);

    mapper_safe_banks();
    wr(0xa000, 0x03);
    flash_autoselect();

    errors += detect_read("KONAMI_ID_REFERENCE",
                          0xa000, 0x03,
                          0x4000, reference);

    if (reference[0] != 0xbf ||
        reference[1] != 0xb7)
        errors++;

    for (unsigned int n = 0; n < 4; n++) {
        int rom_match;
        int unchanged;
        int expected_sram = (n == 1 || n == 2);

        mapper_safe_banks();
        wr(0xa000, values[n]);

        errors += detect_read("KONAMI_AUTOSELECT",
                              0xa000, values[n],
                              0xb000, id[n]);

        rom_match = memcmp(
            id[n], reference, DETECT_SAMPLE) == 0;

        unchanged = memcmp(
            id[n], normal[n], DETECT_SAMPLE) == 0;

        printf("A000H <- %02XH : B000=%-5s\n",
               values[n],
               rom_match ?
                   (unchanged ? "AMB" : "ROM") :
                   (unchanged ? "SRAM" : "ERR"));

        if (expected_sram) {
            if (!unchanged || rom_match) {
                fprintf(stderr,
                        "\n[DETECT DIAG] "
                        "phase=KONAMI_AUTOSELECT "
                        "reg=A000 value=%02X "
                        "expected=SRAM rom_match=%d "
                        "unchanged=%d\n",
                        values[n], rom_match, unchanged);

                detect_compare("KONAMI_AUTOSELECT",
                               "SRAM_CHANGED",
                               0xa000, values[n], 0xb000,
                               normal[n], id[n]);
                errors++;
            }
        }
        else {
            if (!rom_match) {
                detect_compare("KONAMI_AUTOSELECT",
                               "ID_MISMATCH",
                               0xa000, values[n], 0xb000,
                               reference, id[n]);
                errors++;
            }
        }

        errors += detect_read("KONAMI_ID_CHECK",
                              0xa000, values[n],
                              0x4000, check);

        errors += detect_compare("KONAMI_ID_CHECK",
                                 "ID_MISMATCH",
                                 0xa000, values[n], 0x4000,
                                 reference, check);
    }

    mapper_safe_banks();
    wr(0xa000, 0x03);
    flash_reset();

    for (unsigned int n = 0; n < 4; n++) {
        mapper_safe_banks();
        wr(0xa000, values[n]);

        errors += detect_read("KONAMI_RESTORE",
                              0xa000, values[n],
                              0xb000, check);

        errors += detect_compare("KONAMI_RESTORE",
                                 "RESTORE_MISMATCH",
                                 0xa000, values[n], 0xb000,
                                 normal[n], check);
    }

    mapper_safe_banks();
    wr(0xa000, 0x03);

    printf("KONAMI8 read/restore errors: %d\n", errors);

    return errors != 0;
}


static void detect_dump_sample(const char *name,
                               uint16_t addr,
                               const uint8_t *buf)
{
    printf("%s:\n", name);

    for (unsigned int i = 0; i < DETECT_SAMPLE; i++) {
        if ((i & 15) == 0)
            printf("  %04X:", addr + i);

        printf(" %02X", buf[i]);

        if ((i & 15) == 15)
            printf("\n");
    }
}

extern void msxbus_debug_snapshot(void);

static void detect_failure_snapshot(
    const char *phase,
    uint16_t reg,
    uint8_t value,
    uint16_t addr)
{
    printf("\n[DETECT FAILURE SNAPSHOT]\n");
    printf("Phase=%s REG=%04X VALUE=%02X ADDR=%04X\n",
           phase, reg, value, addr);

    msxbus_debug_snapshot();

    printf("Repeated %04X reads:", addr);

    for (unsigned int i = 0; i < 16; i++) {
        uint8_t data = rd(addr);
        printf(" %02X", data);
    }

    printf("\n");

    msxbus_debug_snapshot();

    printf("Interleaved window reads:\n");

    for (unsigned int i = 0; i < 8; i++) {
        uint8_t a = rd(0x4000);
        uint8_t b = rd(0x6000);
        uint8_t c = rd(0x8000);
        uint8_t d = rd(0xa000);

        printf("%u: 4000=%02X 6000=%02X "
               "8000=%02X A000=%02X\n",
               i, a, b, c, d);
    }

    msxbus_debug_snapshot();

    printf("\n[BUS DATA RETENTION TEST]\n");

    static const uint16_t sources[] = {
        0x4000, 0x4001, 0x4002, 0x4003,
        0x4005, 0x4007, 0x4008, 0x400a
    };

    unsigned int matches = 0;
    unsigned int total = 0;

    for (unsigned int round = 0; round < 4; round++) {
        printf("Round %u:\n", round + 1);

        for (unsigned int i = 0;
             i < sizeof(sources) / sizeof(sources[0]); i++) {

            uint8_t source = rd(sources[i]);
            uint8_t target = rd(addr);
            uint8_t repeat = rd(addr);

            printf("  ROM %04X=%02X -> "
                   "%04X=%02X repeat=%02X %s\n",
                   sources[i], source,
                   addr, target, repeat,
                   source == target ? "MATCH" : "DIFFERENT");

            if (source == target)
                matches++;

            total++;
        }
    }

    printf("Previous ROM data matches: %u / %u\n",
           matches, total);

    msxbus_debug_snapshot();

    printf("[END BUS DATA RETENTION TEST]\n");

    if (ascii16 && capacity_mbit == 4 &&
        reg == 0x7000 &&
        (value == 0x20 || value == 0x40 || value == 0x80) &&
        (addr == 0x8000 || addr == 0xa000)) {

        printf("\n[SRAM RESELECT TEST]\n");

        for (unsigned int round = 0; round < 4; round++) {
            uint8_t rom[8];
            uint8_t ram[8];

            wr(0x7000, 0x00);

            for (unsigned int i = 0; i < 8; i++)
                rom[i] = rd(addr + i);

            wr(0x7000, value);

            for (unsigned int i = 0; i < 8; i++)
                ram[i] = rd(addr + i);

            printf("Round %u:\n", round + 1);

            printf("  ROM  %04X:", addr);
            for (unsigned int i = 0; i < 8; i++)
                printf(" %02X", rom[i]);

            printf("\n  SRAM %04X:", addr);
            for (unsigned int i = 0; i < 8; i++)
                printf(" %02X", ram[i]);

            printf("\n");
        }

        msxbus_debug_snapshot();

        printf("[END SRAM RESELECT TEST]\n");
    }

    printf("[END FAILURE SNAPSHOT]\n");
    fflush(stdout);
}

static int detect_test(void)
{
    static const uint16_t regs[] = {
        0x7000, 0x7800
    };

    static const uint8_t values[] = {
        0x00, 0x08, 0x10, 0x20, 0x40, 0x80
    };

    static const uint16_t windows[] = {
        0x4000, 0x6000, 0x8000, 0xa000
    };

    static const char *names[] = {
        "ASCII8", "ASCII16", "KONAMI8"
    };

    uint8_t normal[2][6][4][DETECT_SAMPLE];
    uint8_t id[2][6][4][DETECT_SAMPLE];
    uint8_t reference[4][DETECT_SAMPLE];
    uint8_t check[DETECT_SAMPLE];

    unsigned int candidates = 0x3f;
    unsigned int detected_capacity = 0;
    int detected_mapper = -1;
    int requested = konami8 ? 2 : ascii16 ? 1 : 0;
    int errors = 0;
    int all_rom_match = 1;
    int snapshot_taken = 0;

    printf("\n[AUTOSELECT DETECT TEST]\n");

    /*
     * Release ASCII SRAM without assuming a mapper.
     * Only 6000H-7FFFH bank registers are used.
     */
    mapper_safe_banks();
    flash_reset();
    flash_autoselect();

    if (rd(0x4000) != 0xbf ||
        rd(0x4001) != 0xb7) {
        flash_reset();
        fprintf(stderr, "Initial Flash ID check failed\n");
        return 1;
    }

    /*
     * ASCII SRAM has already been released.
     * Flash is in AUTOSELECT mode.
     * KONAMI8 inhibits SRAM writes at A000H-AFFFH.
     */
    wr(0xa000, 0x03);

    if (rd(0x4000) != 0xbf ||
        rd(0x4001) != 0xb7) {
        flash_reset();
        fprintf(stderr, "Flash ID changed after bank initialization\n");
        return 1;
    }

    flash_reset();

    printf("Initial SRAM selection released\n");

    for (unsigned int r = 0; r < 2; r++) {
        for (unsigned int n = 0; n < 6; n++) {
            mapper_safe_banks();
            wr(regs[r], values[n]);

            for (unsigned int w = 0; w < 4; w++)
                errors += detect_read(
                    "NORMAL", regs[r], values[n],
                    windows[w], normal[r][n][w]);
        }
    }

    mapper_safe_banks();
    flash_autoselect();

    if (rd(0x4000) != 0xbf ||
        rd(0x4001) != 0xb7) {
        printf("Flash ID: FAILED\n");
        errors++;
        goto cleanup;
    }

    printf("Flash ID: BF/B7 OK\n");

    for (unsigned int w = 0; w < 4; w++)
        errors += detect_read(
            "ID_REFERENCE", 0, 0,
            windows[w], reference[w]);

    for (unsigned int r = 0; r < 2; r++) {
        for (unsigned int n = 0; n < 6; n++) {
            mapper_safe_banks();
            wr(regs[r], values[n]);

            printf("%04XH <- %02XH :",
                   regs[r], values[n]);

            for (unsigned int w = 0; w < 4; w++) {
                int rom_match;
                int unchanged;

                errors += detect_read(
                    "AUTOSELECT", regs[r], values[n],
                    windows[w], id[r][n][w]);

                rom_match = memcmp(
                    id[r][n][w], reference[w],
                    DETECT_SAMPLE) == 0;

                unchanged = memcmp(
                    id[r][n][w], normal[r][n][w],
                    DETECT_SAMPLE) == 0;

                printf(" %04X=%-5s", windows[w],
                    rom_match ?
                        (unchanged ? "AMB" : "ROM") :
                        (unchanged ? "SRAM" : "ERR"));

                for (unsigned int m = 0; m < 2; m++) {
                    for (unsigned int c = 0; c < 3; c++) {
                        unsigned int bit = 1u << (m * 3 + c);
                        unsigned int boundary =
                            (m == 0 ? 0x10 : 0x08) << c;

                        int expected_sram =
                            r == (m == 0 ? 1u : 0u) &&
                            values[n] >= boundary &&
                            w >= (m == 0 ? 3u : 2u);

                        if (expected_sram && !unchanged)
                            candidates &= ~bit;

                        if (!expected_sram && !rom_match)
                            candidates &= ~bit;
                    }
                }

                if (!rom_match)
                    all_rom_match = 0;

                if (!rom_match && !unchanged) {
                    if (!snapshot_taken) {
                        snapshot_taken = 1;
                        detect_failure_snapshot(
                            "AUTOSELECT",
                            regs[r], values[n], windows[w]);
                    }

                    printf("\n[DETECT SAMPLE] "
                           "REG=%04X VALUE=%02X WINDOW=%04X\n",
                           regs[r], values[n], windows[w]);

                    detect_dump_sample(
                        "NORMAL", windows[w],
                        normal[r][n][w]);

                    detect_dump_sample(
                        "AUTOSELECT", windows[w],
                        id[r][n][w]);

                    detect_dump_sample(
                        "ID REFERENCE", windows[w],
                        reference[w]);


                    detect_compare("AUTOSELECT",
                                   "NORMAL_MISMATCH",
                                   regs[r], values[n],
                                   windows[w],
                                   normal[r][n][w],
                                   id[r][n][w]);

                    detect_compare("AUTOSELECT",
                                   "ID_MISMATCH",
                                   regs[r], values[n],
                                   windows[w],
                                   reference[w],
                                   id[r][n][w]);
                    errors++;
                }
            }

            printf("\n");
        }
    }

cleanup:
    mapper_safe_banks();
    flash_reset();

    /*
     * Repeat the normal-mode samples after leaving
     * AUTOSELECT, including SRAM-selected windows.
     */
    for (unsigned int r = 0; r < 2; r++) {
        for (unsigned int n = 0; n < 6; n++) {
            mapper_safe_banks();
            wr(regs[r], values[n]);

            for (unsigned int w = 0; w < 4; w++) {
                errors += detect_read(
                    "RESTORE", regs[r], values[n],
                    windows[w], check);

                int mismatch = detect_compare(
                    "RESTORE", "RESTORE_MISMATCH",
                    regs[r], values[n], windows[w],
                    normal[r][n][w], check);

                if (mismatch && !snapshot_taken) {
                    snapshot_taken = 1;
                    detect_failure_snapshot(
                        "RESTORE",
                        regs[r], values[n], windows[w]);
                }

                errors += mismatch;
            }
        }
    }

    mapper_safe_banks();

    printf("\nRead/restore errors: %d\n", errors);
    printf("ASCII candidates: %02XH\n", candidates);

    printf("All AUTOSELECT samples match: %s\n",
           all_rom_match ? "YES" : "NO");

    if (!errors && candidates == 0 && all_rom_match) {
        if (detect_konami8() == 0) {
            printf("Detected: KONAMI8 / 4Mbit\n");
            printf("Requested: %s / %uMbit\n",
                   names[requested], capacity_mbit);

            if (requested != 2 || capacity_mbit != 4) {
                printf("DETECT TEST: MISMATCH\n");
                return 1;
            }

            reset_banks();
            printf("DETECT TEST: PASS\n");
            return 0;
        }
    }

    if (errors || candidates == 0 ||
        (candidates & (candidates - 1)) != 0) {
        printf("Detected mapper/capacity: UNKNOWN\n");
        printf("DETECT TEST: FAILED\n");
        return 1;
    }

    for (unsigned int m = 0; m < 2; m++) {
        for (unsigned int c = 0; c < 3; c++) {
            if (candidates == (1u << (m * 3 + c))) {
                detected_mapper = m;
                detected_capacity = 1u << c;
            }
        }
    }

    printf("Detected: %s / %uMbit\n",
           names[detected_mapper], detected_capacity);

    printf("Requested: %s / %uMbit\n",
           names[requested], capacity_mbit);

    if (detected_mapper != requested ||
        detected_capacity != capacity_mbit) {
        printf("DETECT TEST: MISMATCH\n");
        return 1;
    }

    reset_banks();

    printf("DETECT TEST: PASS\n");
    return 0;
}

extern void msxbus_hardware_reset(void);
extern int msxbus_reinitialize(void);
extern int msxbus_library_reinitialize(void);

static int detect_loop_test(int mode)
{
    const unsigned int count = 500;

    printf("\n[DETECT LOOP TEST]\n");
    printf("bcm2835 initialization: %s\n",
           mode == 3 ? "EVERY ITERATION" : "INITIAL ONLY");
    printf("GPIO reinitialization: %s\n",
           mode >= 2 ? "EVERY ITERATION" : "INITIAL ONLY");
    printf("Hardware reset: %s\n",
           mode ? "EVERY ITERATION" : "INITIAL ONLY");
    printf("Iterations: %u\n", count);

    for (unsigned int i = 1; i <= count; i++) {
        int result;

        printf("\n===== DETECT LOOP %u / %u =====\n",
               i, count);
        fflush(stdout);

        if (mode == 3) {
            printf("BCM2835 REINITIALIZE\n");
            fflush(stdout);

            if (msxbus_library_reinitialize() != 0) {
                fprintf(stderr, "bcm2835 reinitialization failed\n");
                return 1;
            }
        }
        else if (mode == 2) {
            printf("GPIO REINITIALIZE\n");
            fflush(stdout);

            if (msxbus_reinitialize() != 0) {
                fprintf(stderr, "GPIO reinitialization failed\n");
                return 1;
            }
        }
        else if (mode == 1) {
            printf("Hardware RESET\n");
            fflush(stdout);
            msxbus_hardware_reset();
        }

        result = detect_test();

        printf("Exit code: %d\n", result);
        fflush(stdout);

        if (result != 0) {
            printf("DETECT FAILURE CAPTURED AT LOOP %u\n", i);
            return result;
        }
    }

    printf("\nALL %u DETECT LOOPS PASSED\n", count);
    return 0;
}

static int preflight_check(void)
{
    printf("\n[PREFLIGHT CHECK - AUTOSELECT]\n");

    if (detect_test() != 0) {
        fprintf(stderr,
                "PREFLIGHT FAILED: mapper/capacity check\n");
        return 1;
    }

    printf("\nPREFLIGHT: PASS\n");
    return 0;
}

static int detect_sram_start_test(void)
{
    int errors = 0;

    if (!konami8) {
        fprintf(stderr, "KONAMI8 mode required\n");
        return 1;
    }

    for (unsigned int page = 0; page < 2; page++) {
        uint8_t value = 0x10 | (page << 5);

        printf("\n[SRAM START TEST - PAGE %u]\n", page);

        reset_banks();
        wr(0xa000, value);

        printf("Initial SRAM selection: A000H <- %02XH\n",
               value);

        print_bytes(0xb000, 16);

        if (detect_test() != 0)
            errors++;

        reset_banks();
        flash_reset();
    }

    printf("\nSRAM START TEST: %s\n",
           errors ? "FAILED" : "PASS");

    return errors != 0;
}


int main(int argc, char **argv)
{
    int result;
    const char *command;
    const char *filename = NULL;

    int arg = 2;

    if (argc < 3 || argc > 6)
        goto usage;

    if (strcmp(argv[1], "0") == 0)
        slot = 0;
    else if (strcmp(argv[1], "1") == 0)
        slot = 1;
    else
        goto usage;

    configure_mapper(0, 4);

    if (strcmp(argv[arg], "ascii8") == 0 ||
        strcmp(argv[arg], "ascii16") == 0 ||
        strcmp(argv[arg], "konami8") == 0) {

        int mode =
            strcmp(argv[arg], "konami8") == 0 ? 2 :
            strcmp(argv[arg], "ascii16") == 0 ? 1 : 0;
        unsigned int mbit;

        arg++;

        if (arg >= argc)
            goto usage;

        if (strcmp(argv[arg], "1m") == 0)
            mbit = 1;
        else if (strcmp(argv[arg], "2m") == 0)
            mbit = 2;
        else if (strcmp(argv[arg], "4m") == 0)
            mbit = 4;
        else
            goto usage;

        if (mode == 2 && mbit != 4) {
            fprintf(stderr, "KONAMI8 requires 4Mbit switch setting\n");
            return 1;
        }

        configure_mapper(mode, mbit);
        arg++;
    }

    if (arg >= argc)
        goto usage;

    command = argv[arg++];

    if (strcmp(command, "dump") == 0 ||
        strcmp(command, "sram-dump") == 0 ||
        strcmp(command, "plan") == 0 ||
        strcmp(command, "verify") == 0 ||
        strcmp(command, "write") == 0) {
        if (argc != arg + 1)
            goto usage;

        filename = argv[arg];
    }
    else if (strcmp(command, "probe") == 0 ||
             strcmp(command, "bank-test") == 0 ||
             strcmp(command, "sram-test") == 0 ||
             strcmp(command, "capacity-test") == 0 ||
             strcmp(command, "mapper-test") == 0 ||
             strcmp(command, "id-test") == 0 ||
             strcmp(command, "detect-test") == 0 ||
             strcmp(command, "detect-loop-test") == 0 ||
             strcmp(command, "detect-reset-loop-test") == 0 ||
             strcmp(command, "detect-reinit-loop-test") == 0 ||
             strcmp(command, "detect-library-loop-test") == 0 ||
             strcmp(command, "detect-sram-start-test") == 0 ||
             strcmp(command, "test-overlap") == 0 ||
             strcmp(command, "test-program") == 0 ||
             strcmp(command, "test-erase") == 0) {
        if (argc != arg)
            goto usage;
    }
    else
        goto usage;

    if (!konami8 &&
        strcmp(command, "test-overlap") == 0) {
        fprintf(stderr, "KONAMI8 mode required\n");
        return 1;
    }

    const char *delay_env = getenv("SIMPLEMEGA_BUS_DELAY_US");

    if (delay_env) {
        if (strcmp(delay_env, "0") == 0)
            bus_delay_us = 0;
        else if (strcmp(delay_env, "1") == 0)
            bus_delay_us = 1;
        else if (strcmp(delay_env, "10") == 0)
            bus_delay_us = 10;
        else {
            fprintf(stderr,
                "Invalid SIMPLEMEGA_BUS_DELAY_US (use 0, 1 or 10)\n");
            return 1;
        }
    }

    if (bus_delay_us && strcmp(command, "detect-test") != 0) {
        fprintf(stderr,
            "Experimental bus delay is restricted to detect-test\n");
        return 1;
    }

    const char *read_delay_env =
        getenv("SIMPLEMEGA_READ_DELAY_US");

    if (read_delay_env) {
        if (strcmp(read_delay_env, "0") == 0)
            simplemega_read_delay_us = 0;
        else if (strcmp(read_delay_env, "1") == 0)
            simplemega_read_delay_us = 1;
        else if (strcmp(read_delay_env, "10") == 0)
            simplemega_read_delay_us = 10;
        else {
            fprintf(stderr,
                "Invalid SIMPLEMEGA_READ_DELAY_US (use 0, 1 or 10)\n");
            return 1;
        }
    }

#ifndef SIMPLEMEGA_TIMING_TEST
    if (simplemega_read_delay_us) {
        fprintf(stderr, "Timing test build required\n");
        return 1;
    }
#endif

    if (simplemega_read_delay_us &&
        strcmp(command, "detect-test") != 0) {
        fprintf(stderr,
            "Experimental read delay is restricted to detect-test\n");
        return 1;
    }

    if (bus_delay_us && simplemega_read_delay_us) {
        fprintf(stderr,
            "Do not combine bus delay and read delay experiments\n");
        return 1;
    }

    const char *release_delay_env =
        getenv("SIMPLEMEGA_RELEASE_DELAY_US");

    if (release_delay_env) {
        if (strcmp(release_delay_env, "0") == 0)
            simplemega_release_delay_us = 0;
        else if (strcmp(release_delay_env, "1") == 0)
            simplemega_release_delay_us = 1;
        else if (strcmp(release_delay_env, "10") == 0)
            simplemega_release_delay_us = 10;
        else {
            fprintf(stderr,
                "Invalid SIMPLEMEGA_RELEASE_DELAY_US (use 0, 1 or 10)\n");
            return 1;
        }
    }

#ifndef SIMPLEMEGA_TIMING_TEST
    if (simplemega_release_delay_us) {
        fprintf(stderr, "Timing test build required\n");
        return 1;
    }
#endif

    if (simplemega_release_delay_us &&
        strcmp(command, "detect-test") != 0) {
        fprintf(stderr,
            "Experimental release delay is restricted to detect-test\n");
        return 1;
    }

    if (simplemega_release_delay_us &&
        (bus_delay_us || simplemega_read_delay_us)) {
        fprintf(stderr,
            "Do not combine timing experiments\n");
        return 1;
    }

    const char *recovery_env =
        getenv("SIMPLEMEGA_RECOVERY_MODE");

    if (recovery_env) {
        if (strcmp(recovery_env, "off") == 0)
            recovery_mode = 0;
        else if (strcmp(recovery_env, "poll") == 0)
            recovery_mode = 1;
        else if (strcmp(recovery_env, "idle") == 0)
            recovery_mode = 2;
        else {
            fprintf(stderr, "Invalid recovery mode\n");
            return 1;
        }
    }

    if (recovery_mode &&
        (!ascii16 || capacity_mbit != 4 ||
         strcmp(command, "detect-test") != 0 ||
         bus_delay_us ||
         simplemega_read_delay_us ||
         simplemega_release_delay_us)) {

        fprintf(stderr,
            "Recovery test requires ASCII16/4m detect-test "
            "with all timing delays disabled\n");
        return 1;
    }

    const char *idle_env =
        getenv("SIMPLEMEGA_RECOVERY_IDLE_US");

    if (idle_env) {
        if (strcmp(idle_env, "1000") == 0 ||
            strcmp(idle_env, "10000") == 0 ||
            strcmp(idle_env, "30000") == 0 ||
            strcmp(idle_env, "50000") == 0 ||
            strcmp(idle_env, "70000") == 0 ||
            strcmp(idle_env, "100000") == 0) {
            recovery_idle_us = (unsigned int)atoi(idle_env);
        }
        else {
            fprintf(stderr, "Invalid recovery idle time\n");
            return 1;
        }
    }

    unsigned int startup_delay_ms = 600;

    const char *startup_env =
        getenv("SIMPLEMEGA_STARTUP_DELAY_MS");

    if (startup_env) {
        if (strcmp(startup_env, "0") == 0 ||
            strcmp(startup_env, "100") == 0 ||
            strcmp(startup_env, "300") == 0 ||
            strcmp(startup_env, "600") == 0 ||
            strcmp(startup_env, "1000") == 0) {

            startup_delay_ms =
                (unsigned int)atoi(startup_env);
        }
        else {
            fprintf(stderr, "Invalid startup delay\n");
            return 1;
        }
    }

    if (startup_env &&
        (strcmp(command, "detect-test") != 0 ||
         recovery_mode ||
         bus_delay_us ||
         simplemega_read_delay_us ||
         simplemega_release_delay_us)) {

        fprintf(stderr,
            "Startup delay requires detect-test "
            "with other diagnostics disabled\n");
        return 1;
    }

    printf("SIMPLEMEGA FLASH v%s\n", VERSION);
    printf("Startup delay: %u ms\n", startup_delay_ms);

    if (recovery_mode == 2)
        printf("Recovery idle delay: %u us\n",
               recovery_idle_us);
    printf("Recovery diagnostic: %s\n",
           recovery_mode == 1 ? "POLL" :
           recovery_mode == 2 ? "IDLE" : "OFF");
    printf("Additional release delay: %u us\n",
           simplemega_release_delay_us);
    printf("Additional read delay: %u us\n",
           simplemega_read_delay_us);
    printf("Additional bus delay: %u us\n", bus_delay_us);
    printf("SLOT=%d\n", slot);
    printf("REQUIRED: %s / %uMbit\n",
           konami8 ? "KONAMI8" : ascii16 ? "ASCII16" : "ASCII8",
           capacity_mbit);
    if (strcmp(command, "test-overlap") == 0)
        printf("WARNING: KONAMI8 OVERLAP PROGRAM TEST\n");
    else if (strcmp(command, "test-program") == 0)
        printf("WARNING: ONE BYTE PROGRAM TEST\n");
    else if (strcmp(command, "test-erase") == 0)
        printf("WARNING: SECTOR %u ERASE TEST\n",
               rom_capacity / SECTOR_SIZE - 1);
    else if (strcmp(command, "write") == 0)
        printf("WARNING: FLASH CONTENT WILL BE MODIFIED\n");
    else
        printf("NO FLASH PROGRAM OR ERASE\n");

    if (setup_io() != 0)
        return 1;

    if (startup_delay_ms) {
        uint64_t start = recovery_now_us();

        bcm2835_delay(startup_delay_ms);

        printf("Startup wait completed: %llu us\n",
               (unsigned long long)
               (recovery_now_us() - start));
    }

    if (strcmp(command, "mapper-test") != 0 &&
        strcmp(command, "capacity-test") != 0 &&
        strcmp(command, "detect-test") != 0 &&
        strcmp(command, "detect-loop-test") != 0 &&
        strcmp(command, "detect-reset-loop-test") != 0 &&
        strcmp(command, "detect-reinit-loop-test") != 0 &&
        strcmp(command, "detect-library-loop-test") != 0) {

        if (preflight_check() != 0) {
            clear_io();
            return 1;
        }
    }

    if (strcmp(command, "probe") == 0)
        result = flash_probe();
    else if (strcmp(command, "bank-test") == 0)
        result = flash_bank_test();
    else if (strcmp(command, "sram-test") == 0)
        result = sram_test();
    else if (strcmp(command, "capacity-test") == 0)
        result = mapper_test() == 0 ?
                 capacity_test() : 1;
    else if (strcmp(command, "mapper-test") == 0)
        result = mapper_test();
    else if (strcmp(command, "id-test") == 0)
        result = id_test();
    else if (strcmp(command, "detect-test") == 0)
        result = detect_test();
    else if (strcmp(command, "detect-loop-test") == 0)
        result = detect_loop_test(0);
    else if (strcmp(command, "detect-reset-loop-test") == 0)
        result = detect_loop_test(1);
    else if (strcmp(command, "detect-reinit-loop-test") == 0)
        result = detect_loop_test(2);
    else if (strcmp(command, "detect-library-loop-test") == 0)
        result = detect_loop_test(3);
    else if (strcmp(command, "detect-sram-start-test") == 0)
        result = detect_sram_start_test();
    else if (strcmp(command, "test-overlap") == 0)
        result = flash_test_overlap();
    else if (strcmp(command, "test-program") == 0)
        result = flash_test_program();
    else if (strcmp(command, "test-erase") == 0)
        result = flash_test_erase();
    else if (strcmp(command, "write") == 0)
        result = flash_write(filename);
    else if (strcmp(command, "plan") == 0)
        result = flash_plan(filename);
    else if (strcmp(command, "verify") == 0)
        result = flash_verify(filename);
    else if (strcmp(command, "sram-dump") == 0)
        result = sram_dump(filename);
    else
        result = flash_dump(filename);

    clear_io();
    return result;

usage:
    fprintf(stderr,
        "SIMPLEMEGA FLASH v" VERSION "\n"
        "Usage:\n"
        "  Extended syntax: <slot> ascii8|ascii16|konami8 1m|2m|4m command [filename]\n"
        "  Diagnostic: capacity-test (ASCII8/ASCII16)\n"
        "  Diagnostic: mapper-test (all mappers)\n"
        "  Diagnostic: detect-test (mapper/capacity detection)\n"
        "  Diagnostic: detect-loop-test (500 iterations)\n"
        "  Diagnostic: detect-reset-loop-test (500 resets)\n"
        "  Diagnostic: detect-reinit-loop-test (500 reinitializations)\n"
        "  Diagnostic: detect-library-loop-test (500 library reinitializations)\n"
        "  Legacy syntax (ASCII8 / 4Mbit):\n"
        "  %s <slot> probe\n"
        "  %s <slot> bank-test\n"
        "  %s <slot> dump filename\n"
        "  %s <slot> sram-dump filename\n"
        "  %s <slot> test-program\n"
        "  %s <slot> test-erase\n"
        "  %s <slot> plan filename\n"
        "  %s <slot> verify filename\n"
        "  %s <slot> write filename\n",
        argv[0], argv[0], argv[0], argv[0],
        argv[0], argv[0], argv[0], argv[0], argv[0]);

    return 1;
}
