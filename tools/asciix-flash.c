#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern int setup_io(void);
extern void clear_io(void);
extern int msxread(int slot, unsigned short addr);
extern void msxwrite(int slot, unsigned short addr,
                     unsigned char value);

static int slot = 0;

void boardSetInt(unsigned int value)
{
    (void)value;
}

static void select_bank(int window, unsigned int bank)
{
    unsigned short addr =
        (window == 0 ? 0x6000 : 0x7000)
        | (bank & 0x0f00);

    msxwrite(slot, addr, bank & 0xff);
}

static void wr(unsigned short addr, unsigned char value)
{
    msxwrite(slot, addr, value);
}

static unsigned char rd(unsigned short addr)
{
    return msxread(slot, addr) & 255;
}

static void flash_reset(void)
{
    wr(0x4000, 0xf0);
}

static void flash_unlock(void)
{
    wr(0x4aaa, 0xaa);
    wr(0x4555, 0x55);
}

static void flash_autoselect(void)
{
    flash_unlock();
    wr(0x4aaa, 0x90);
}

static unsigned char cfi_read(unsigned int offset)
{
    return rd(0x4000 + offset * 2);
}


#define MAX_FLASH_REGIONS 8

typedef struct {
    uint32_t start;
    uint32_t count;
    uint32_t size;
} FlashRegion;

typedef struct {
    uint32_t size;
    uint32_t banks;
    uint32_t buffer_size;
    unsigned int command_set;
    unsigned int region_count;
    unsigned int sector_count;
    FlashRegion regions[MAX_FLASH_REGIONS];
} FlashGeometry;

static FlashGeometry geometry;

static unsigned int cfi_read16(unsigned int offset)
{
    return cfi_read(offset)
         | (cfi_read(offset + 1) << 8);
}

static int flash_get_geometry(void)
{
    FlashGeometry g = {0};
    uint64_t total = 0;

    select_bank(0, 0);
    select_bank(1, 0);
    flash_reset();

    wr(0x40aa, 0x98);

    if (cfi_read(0x10) != 'Q' ||
        cfi_read(0x11) != 'R' ||
        cfi_read(0x12) != 'Y')
        goto failed;

    unsigned int exponent = cfi_read(0x27);
    unsigned int buffer_exp = cfi_read16(0x2a);

    g.command_set = cfi_read16(0x13);
    g.region_count = cfi_read(0x2c);

    if (g.command_set != 2 ||
        exponent < 15 || exponent > 26 ||
        buffer_exp > 8 ||
        g.region_count == 0 ||
        g.region_count > MAX_FLASH_REGIONS)
        goto failed;

    g.size = 1u << exponent;
    g.banks = g.size / 0x4000;
    g.buffer_size = 1u << buffer_exp;

    for (unsigned int i = 0; i < g.region_count; i++) {
        unsigned int p = 0x2d + i * 4;
        unsigned int units = cfi_read16(p + 2);

        FlashRegion *r = &g.regions[i];

        r->start = (uint32_t)total;
        r->count = cfi_read16(p) + 1;
        r->size = units ? units * 256u : 128u;

        total += (uint64_t)r->count * r->size;

        if (total > g.size)
            goto failed;

        g.sector_count += r->count;
    }

    if (total != g.size)
        goto failed;

    flash_reset();
    geometry = g;
    return 0;

failed:
    flash_reset();
    fprintf(stderr,
        "ABORT: unsupported or invalid CFI geometry\n");
    return 1;
}

static void flash_print_geometry(void)
{
    printf("\n[FLASH GEOMETRY]\n");
    printf("Capacity: %u bytes (%.2f MiB)\n",
           geometry.size,
           geometry.size / 1048576.0);
    printf("Banks: %u\n", geometry.banks);
    printf("Write buffer: %u bytes\n",
           geometry.buffer_size);
    printf("Command set: %04X\n",
           geometry.command_set);
    printf("Sectors: %u\n",
           geometry.sector_count);

    for (unsigned int i = 0;
         i < geometry.region_count; i++) {

        FlashRegion *r = &geometry.regions[i];

        printf("Region %u: %06XH-%06XH"
               "  %u x %u bytes\n",
               i, r->start,
               r->start + r->count * r->size - 1,
               r->count, r->size);
    }
}

static void dump(unsigned short addr, unsigned int size)
{
    for (unsigned int i = 0; i < size; i++) {
        if ((i & 15) == 0)
            printf("\n%04X: ", addr + i);

        printf("%02X ", rd(addr + i));
    }

    printf("\n");
}

static int flash_info(void)
{
    unsigned char before[32];
    int result = 0;

    select_bank(0, 0);
    select_bank(1, 0);
    flash_reset();

    for (int i = 0; i < 32; i++)
        before[i] = rd(0x4000 + i);

    printf("\n[ROM HEADER BEFORE]\n");
    dump(0x4000, 32);

    printf("\n[AUTOSELECT]\n");

    flash_autoselect();

    printf("Manufacturer ID : %02X\n", rd(0x4000));
    printf("Device ID       : %02X\n", rd(0x4002));
    printf("Device ID 2     : %02X\n", rd(0x401c));
    printf("Device ID 3     : %02X\n", rd(0x401e));

    dump(0x4000, 64);

    flash_reset();

    printf("\n[CFI QUERY]\n");

    wr(0x40aa, 0x98);

    unsigned char q = cfi_read(0x10);
    unsigned char r = cfi_read(0x11);
    unsigned char y = cfi_read(0x12);

    printf("CFI signature: %02X %02X %02X\n",
           q, r, y);

    if (q == 'Q' && r == 'R' && y == 'Y') {
        printf("CFI signature: QRY - OK\n");

        unsigned int exponent = cfi_read(0x27);
        unsigned int command_set =
            cfi_read(0x13) |
            (cfi_read(0x14) << 8);

        unsigned int buffer_exp =
            cfi_read(0x2a) |
            (cfi_read(0x2b) << 8);

        unsigned int regions = cfi_read(0x2c);

        printf("Command set: %04X\n", command_set);

        if (exponent < 32) {
            unsigned int bytes = 1u << exponent;

            printf("Flash size: %u bytes\n", bytes);
            printf("Flash size: %.2f MiB\n",
                   bytes / 1048576.0);
            printf("16KB banks: %u\n", bytes / 16384);
        }

        if (buffer_exp < 32)
            printf("Write buffer: %u bytes\n",
                   1u << buffer_exp);

        printf("Erase regions: %u\n", regions);

        if (regions >= 1 && regions <= 8) {
            for (unsigned int i = 0; i < regions; i++) {
                unsigned int p = 0x2d + i * 4;

                unsigned int count =
                    1 + (cfi_read(p) |
                        (cfi_read(p + 1) << 8));

                unsigned int units =
                    cfi_read(p + 2) |
                    (cfi_read(p + 3) << 8);

                unsigned int size =
                    units ? units * 256u : 128u;

                printf("Region %u: %u x %u bytes\n",
                       i, count, size);
            }
        }
    }
    else {
        printf("CFI signature: FAILED\n");
        result = 1;
    }

    printf("\n[RAW CFI DATA]\n");
    dump(0x4000, 512);

    flash_reset();

    printf("\n[ROM HEADER AFTER]\n");
    dump(0x4000, 32);

    int match = 1;

    for (int i = 0; i < 32; i++) {
        if (before[i] != rd(0x4000 + i))
            match = 0;
    }

    printf("\nROM header restore: %s\n",
           match ? "OK" : "FAILED");

    if (!match)
        result = 1;

    return result;
}


static int flash_dump(const char *filename)
{
    unsigned char buffer[0x4000];
    if (flash_get_geometry())
        return 1;

    flash_print_geometry();

    const unsigned int banks = geometry.banks;

    FILE *fp = fopen(filename, "wbx");

    if (!fp) {
        perror(filename);
        return 1;
    }

    select_bank(0, 0);
    select_bank(1, 0);
    flash_reset();

    printf("Dumping %u banks (%.2f MiB)\n",
           banks, geometry.size / 1048576.0);

    int result = 0;

    for (unsigned int bank = 0; bank < banks; bank++) {
        select_bank(0, bank);

        for (unsigned int i = 0; i < sizeof(buffer); i++)
            buffer[i] = rd(0x4000 + i);

        if (fwrite(buffer, 1, sizeof(buffer), fp)
                != sizeof(buffer)) {
            perror("fwrite");
            result = 1;
            break;
        }

        printf("\rBank %3u/%u  %6.2f%%",
               bank + 1, banks,
               (bank + 1) * 100.0 / banks);

        fflush(stdout);
    }

    printf("\n");

    select_bank(0, 0);
    select_bank(1, 0);

    if (fclose(fp) != 0) {
        perror("fclose");
        result = 1;
    }

    if (!result)
        printf("Dump completed: %s\n", filename);
    else
        printf("Dump failed: %s\n", filename);

    return result;
}



static int flash_verify(const char *filename)
{
    unsigned char buffer[0x4000];
    uint32_t mismatches = 0;
    uint32_t offset = 0;
    int result = 1;

    if (flash_get_geometry())
        return 1;

    flash_print_geometry();

    FILE *fp = fopen(filename, "rb");

    if (!fp) {
        perror(filename);
        return 1;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        perror("fseek");
        goto done;
    }

    long size = ftell(fp);

    if (size <= 0 ||
        (uint64_t)size > geometry.size) {
        fprintf(stderr,
            "ABORT: invalid ROM file size\n");
        goto done;
    }

    if (fseek(fp, 0, SEEK_SET) != 0) {
        perror("fseek");
        goto done;
    }

    printf("\n[ROM VERIFY]\n");
    printf("File: %s\n", filename);
    printf("Size: %ld bytes\n", size);
    printf("Range: 000000H-%06lXH\n", size - 1);

    while (offset < (uint32_t)size) {

        unsigned int count = (uint32_t)size - offset;

        if (count > sizeof(buffer))
            count = sizeof(buffer);

        if (fread(buffer, 1, count, fp) != count) {
            fprintf(stderr, "ROM file read error\n");
            goto done;
        }

        select_bank(0, offset >> 14);

        for (unsigned int i = 0; i < count; i++) {

            unsigned char actual = rd(0x4000 + i);

            if (actual != buffer[i]) {

                if (mismatches == 0)
                    printf("\n");

                if (mismatches < 16)
                    printf("%06XH: expected=%02X "
                           "actual=%02X\n",
                           offset + i,
                           buffer[i], actual);

                mismatches++;
            }
        }

        offset += count;

        printf("\rVerified %u/%ld bytes  %6.2f%%",
               offset, size,
               offset * 100.0 / size);

        fflush(stdout);
    }

    printf("\n");
    printf("Mismatched bytes: %u\n", mismatches);
    printf("ROM VERIFY %s\n",
           mismatches ? "FAILED" : "OK");

    result = mismatches ? 1 : 0;

done:
    fclose(fp);
    select_bank(0, 0);
    select_bank(1, 0);
    return result;
}


typedef enum {
    SECTOR_SKIP,
    SECTOR_PROGRAM,
    SECTOR_ERASE_PROGRAM
} SectorAction;

static SectorAction classify_sector(
    const unsigned char *actual,
    const unsigned char *desired,
    uint32_t size)
{
    int changed = 0;
    int erase_required = 0;

    for (uint32_t i = 0; i < size; i++) {
        if (actual[i] != desired[i])
            changed = 1;

        if ((actual[i] & desired[i]) != desired[i])
            erase_required = 1;
    }

    if (!changed)
        return SECTOR_SKIP;

    if (erase_required)
        return SECTOR_ERASE_PROGRAM;

    return SECTOR_PROGRAM;
}

static void flash_read_range(
    uint32_t offset,
    unsigned char *buffer,
    uint32_t size)
{
    while (size) {
        uint32_t in_bank = offset & 0x3fff;
        uint32_t count = 0x4000 - in_bank;

        if (count > size)
            count = size;

        select_bank(0, offset >> 14);

        for (uint32_t i = 0; i < count; i++)
            buffer[i] = rd(0x4000 + in_bank + i);

        offset += count;
        buffer += count;
        size -= count;
    }
}


static int flash_erase_sector(
    uint32_t start, uint32_t size);

static int flash_program_block(
    uint32_t physical,
    const unsigned char *data,
    uint32_t count);

static int block_is_blank(
    const unsigned char *data,
    uint32_t size)
{
    for (uint32_t i = 0; i < size; i++) {
        if (data[i] != 0xff)
            return 0;
    }

    return 1;
}

/* Conservative policy: do not reprogram a nonblank
 * write-buffer block without erasing its sector. */
static SectorAction classify_safe_sector(
    const unsigned char *actual,
    const unsigned char *desired,
    uint32_t size)
{
    SectorAction action =
        classify_sector(actual, desired, size);

    if (action != SECTOR_PROGRAM)
        return action;

    for (uint32_t i = 0; i < size;
         i += geometry.buffer_size) {

        uint32_t count = size - i;

        if (count > geometry.buffer_size)
            count = geometry.buffer_size;

        if (memcmp(actual + i, desired + i, count) &&
            !block_is_blank(actual + i, count))
            return SECTOR_ERASE_PROGRAM;
    }

    return SECTOR_PROGRAM;
}

static int flash_apply_sector(
    uint32_t start,
    uint32_t size,
    unsigned char *actual,
    const unsigned char *desired,
    SectorAction action)
{
    if (action == SECTOR_SKIP)
        return 0;

    if (action == SECTOR_ERASE_PROGRAM) {
        if (flash_erase_sector(start, size))
            return 1;

        memset(actual, 0xff, size);
    }

    for (uint32_t i = 0; i < size;
         i += geometry.buffer_size) {

        uint32_t count = size - i;

        if (count > geometry.buffer_size)
            count = geometry.buffer_size;

        if (!memcmp(actual + i, desired + i, count))
            continue;

        if (flash_program_block(
                start + i, desired + i, count))
            return 1;
    }

    flash_reset();
    flash_read_range(start, actual, size);

    for (uint32_t i = 0; i < size; i++) {
        if (actual[i] != desired[i]) {
            fprintf(stderr,
                "Verify failed at %06XH: "
                "expected=%02X actual=%02X\n",
                start + i, desired[i], actual[i]);

            return 1;
        }
    }

    return 0;
}


static int flash_save_backup(
    const unsigned char *data,
    uint32_t size)
{
    char filename[128];
    char timestamp[32];

    time_t now = time(NULL);
    struct tm tm_now;

    if (!localtime_r(&now, &tm_now) ||
        !strftime(timestamp, sizeof(timestamp),
                  "%Y%m%d-%H%M%S", &tm_now)) {

        fprintf(stderr, "Backup timestamp error\n");
        return 1;
    }

    snprintf(filename, sizeof(filename),
             "asciix-backup-slot%d-%s.rom",
             slot, timestamp);

    FILE *fp = fopen(filename, "wbx");

    if (!fp) {
        perror(filename);
        return 1;
    }

    int failed = 0;

    if (fwrite(data, 1, size, fp) != size)
        failed = 1;

    if (fflush(fp) != 0)
        failed = 1;

    if (fsync(fileno(fp)) != 0)
        failed = 1;

    if (fclose(fp) != 0)
        failed = 1;

    if (failed) {
        fprintf(stderr,
            "BACKUP FAILED: %s\n"
            "Flash write cancelled.\n", filename);

        return 1;
    }

    /* Read back the saved backup before writing flash. */
    fp = fopen(filename, "rb");

    if (!fp) {
        perror(filename);
        return 1;
    }

    unsigned char buffer[4096];

    for (uint32_t i = 0; i < size;
         i += sizeof(buffer)) {

        uint32_t count = size - i;

        if (count > sizeof(buffer))
            count = sizeof(buffer);

        if (fread(buffer, 1, count, fp) != count ||
            memcmp(buffer, data + i, count)) {

            failed = 1;
            break;
        }
    }

    if (fclose(fp) != 0)
        failed = 1;

    if (failed) {
        fprintf(stderr,
            "BACKUP VERIFY FAILED: %s\n", filename);
        return 1;
    }

    printf("Backup saved: %s\n", filename);
    printf("Backup size: %u bytes\n", size);
    printf("Backup verify: OK\n");

    return 0;
}

static int flash_verify_image(
    const unsigned char *expected,
    uint32_t size)
{
    unsigned char buffer[0x4000];
    uint32_t mismatches = 0;

    printf("\n[FULL FLASH VERIFY]\n");

    flash_reset();

    for (uint32_t offset = 0; offset < size;
         offset += sizeof(buffer)) {

        uint32_t count = size - offset;

        if (count > sizeof(buffer))
            count = sizeof(buffer);

        flash_read_range(offset, buffer, count);

        for (uint32_t i = 0; i < count; i++) {
            if (buffer[i] != expected[offset + i]) {

                if (mismatches < 16)
                    printf("%06XH: expected=%02X "
                           "actual=%02X\n",
                           offset + i,
                           expected[offset + i],
                           buffer[i]);

                mismatches++;
            }
        }
    }

    printf("Verified bytes: %u\n", size);
    printf("Mismatched bytes: %u\n", mismatches);

    printf("FULL FLASH VERIFY %s\n",
           mismatches ? "FAILED" : "OK");

    return mismatches ? 1 : 0;
}

static int flash_plan(const char *filename, int execute)
{
    unsigned char *actual = NULL;
    unsigned char *desired = NULL;
    SectorAction *actions = NULL;
    FILE *fp = NULL;

    uint32_t skipped = 0;
    uint32_t program = 0;
    uint32_t erase = 0;
    uint32_t untouched = 0;
    uint32_t changed_bytes = 0;
    uint32_t sector = 0;

    int result = 1;

    if (flash_get_geometry())
        return 1;

    flash_print_geometry();

    if (execute &&
        (geometry.size != 0x800000 ||
         geometry.buffer_size != 256 ||
         geometry.region_count != 2 ||
         geometry.regions[0].count != 8 ||
         geometry.regions[0].size != 8192 ||
         geometry.regions[1].count != 127 ||
         geometry.regions[1].size != 65536)) {

        fprintf(stderr,
            "ABORT: untested flash geometry\n");
        goto done;
    }

    fp = fopen(filename, "rb");

    if (!fp) {
        perror(filename);
        goto done;
    }

    if (fseek(fp, 0, SEEK_END) != 0) {
        perror("fseek");
        goto done;
    }

    long size = ftell(fp);

    if (size <= 0 ||
        (uint64_t)size > geometry.size) {

        fprintf(stderr, "ABORT: invalid ROM size\n");
        goto done;
    }

    if (fseek(fp, 0, SEEK_SET) != 0) {
        perror("fseek");
        goto done;
    }

    actual = malloc(geometry.size);
    desired = malloc(geometry.size);

    actions = calloc(geometry.sector_count,
                     sizeof(*actions));

    if (!actual || !desired || !actions) {
        fprintf(stderr, "Out of memory\n");
        goto done;
    }

    printf("\nReading current flash image...\n");

    flash_read_range(0, actual, geometry.size);

    memcpy(desired, actual, geometry.size);

    if (fread(desired, 1, (size_t)size, fp)
            != (size_t)size) {

        fprintf(stderr, "ROM file read error\n");
        goto done;
    }

    if (fgetc(fp) != EOF || ferror(fp)) {
        fprintf(stderr, "ROM file changed or read error\n");
        goto done;
    }

    int close_result = fclose(fp);
    fp = NULL;

    if (close_result != 0) {
        perror("fclose");
        goto done;
    }

    printf("\n[ROM WRITE PLAN]\n");
    printf("File: %s\n", filename);
    printf("Size: %ld bytes\n", size);
    printf("Outside file range: PRESERVE\n\n");

    /* Pass 1: build the complete write plan. */
    for (unsigned int r = 0;
         r < geometry.region_count; r++) {

        FlashRegion *region = &geometry.regions[r];

        for (uint32_t n = 0;
             n < region->count; n++, sector++) {

            uint32_t start =
                region->start + n * region->size;

            if (start >= (uint32_t)size) {
                untouched++;
                continue;
            }

            uint32_t differences = 0;

            for (uint32_t i = 0;
                 i < region->size; i++) {

                if (actual[start + i] !=
                    desired[start + i])
                    differences++;
            }

            changed_bytes += differences;

            SectorAction action = classify_safe_sector(
                actual + start,
                desired + start,
                region->size);

            actions[sector] = action;

            const char *name;

            switch (action) {
            case SECTOR_SKIP:
                skipped++;
                continue;

            case SECTOR_PROGRAM:
                program++;
                name = "PROGRAM";
                break;

            default:
                erase++;
                name = "ERASE + PROGRAM";
                break;
            }

            printf("Sector %3u: %06XH-%06XH"
                   "  %-16s  %u changed bytes\n",
                   sector, start,
                   start + region->size - 1,
                   name, differences);
        }
    }

    printf("\n[PLAN SUMMARY]\n");
    printf("Total sectors:      %u\n",
           geometry.sector_count);
    printf("Unchanged sectors:  %u\n", skipped);
    printf("Program only:       %u\n", program);
    printf("Erase + program:    %u\n", erase);
    printf("Outside file range: %u\n", untouched);
    printf("Changed bytes:      %u\n", changed_bytes);

    if (!execute) {
        printf("\nPLAN OK - NO FLASH CHANGES\n");
        result = 0;
        goto done;
    }

    if (!changed_bytes) {
        printf("\nNo changes required.\n");
        printf("Backup skipped.\n");
        printf("ROM WRITE OK - NO FLASH CHANGES\n");

        result = 0;
        goto done;
    }

    char answer[32];

    printf("\nWARNING: FLASH WRITE ENABLED\n");
    printf("Slot: %d\n", slot);
    printf("Sectors to modify: %u\n", program + erase);
    printf("Type WRITE to continue: ");
    fflush(stdout);

    if (!fgets(answer, sizeof(answer), stdin) ||
        strcmp(answer, "WRITE\n")) {

        printf("Cancelled - NO FLASH CHANGES\n");
        goto done;
    }

    printf("\n[AUTOMATIC BACKUP]\n");

    if (flash_save_backup(actual, geometry.size))
        goto done;

    /* Confirm that the flash has not changed since
     * the original snapshot was taken. */
    printf("\n[PRE-WRITE CHECK]\n");

    if (flash_verify_image(actual, geometry.size)) {
        fprintf(stderr,
            "ABORT: flash changed before write\n");
        goto done;
    }

    printf("\n[ROM WRITE]\n");

    sector = 0;

    /* Pass 2: execute the confirmed write plan. */
    for (unsigned int r = 0;
         r < geometry.region_count; r++) {

        FlashRegion *region = &geometry.regions[r];

        for (uint32_t n = 0;
             n < region->count; n++, sector++) {

            SectorAction action = actions[sector];

            if (action == SECTOR_SKIP)
                continue;

            uint32_t start =
                region->start + n * region->size;

            printf("Sector %3u: %06XH-%06XH  %s\n",
                   sector, start,
                   start + region->size - 1,
                   action == SECTOR_PROGRAM
                   ? "PROGRAM" : "ERASE + PROGRAM");

            fflush(stdout);

            if (flash_apply_sector(
                    start, region->size,
                    actual + start,
                    desired + start, action)) {

                fprintf(stderr,
                    "WRITE FAILED at sector %u\n"
                    "Keep the automatic backup.\n"
                    "Do not retry automatically.\n",
                    sector);

                goto done;
            }

            printf("Sector %u: VERIFY OK\n", sector);
        }
    }

    if (flash_verify_image(desired, geometry.size)) {
        fprintf(stderr,
            "ROM WRITE FAILED - FINAL VERIFY ERROR\n");
        goto done;
    }

    printf("\n[WRITE SUMMARY]\n");
    printf("Program only:    %u\n", program);
    printf("Erase + program: %u\n", erase);
    printf("Changed bytes:   %u\n", changed_bytes);
    printf("\nROM WRITE OK\n");

    result = 0;

done:
    free(actual);
    free(desired);
    free(actions);

    if (fp)
        fclose(fp);

    select_bank(0, 0);
    select_bank(1, 0);

    return result;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000
         + ts.tv_nsec / 1000000;
}

static int flash_wait(unsigned short addr,
                      unsigned char expected,
                      unsigned int timeout_ms)
{
    uint64_t start = monotonic_ms();

    while (monotonic_ms() - start < timeout_ms) {
        unsigned char a = rd(addr);
        unsigned char b = rd(addr);

        if (((a ^ b) & 0x40) == 0) {
            if (b == expected && rd(addr) == expected)
                return 0;
        }
        else if (b & 0x20) {
            a = rd(addr);
            b = rd(addr);

            if ((a ^ b) & 0x40) {
                fprintf(stderr, "Flash DQ5 error\n");
                return 1;
            }

            if (b == expected)
                return 0;
        }
    }

    fprintf(stderr, "Flash operation timeout\n");
    return 1;
}

static int flash_test_program(void)
{
    const unsigned int first_bank = 508;
    const unsigned short addr = 0x4000;
    const unsigned char value = 0xa5;

    printf("\n[BYTE PROGRAM TEST]\n");
    printf("Physical address: 7F0000H\n");
    printf("Sector: 134\n");
    printf("Bank: %u\n", first_bank);
    printf("Test data: %02X\n", value);

    select_bank(0, 0);
    select_bank(1, 0);
    flash_reset();

    printf("Checking target sector...\n");

    for (unsigned int bank = first_bank;
         bank < first_bank + 4; bank++) {

        select_bank(0, bank);

        for (unsigned int i = 0; i < 0x4000; i++) {
            if (rd(0x4000 + i) != 0xff) {
                fprintf(stderr,
                    "ABORT: sector is not empty\n");

                select_bank(0, 0);
                return 1;
            }
        }
    }

    printf("Sector blank check: OK\n");

    select_bank(0, first_bank);

    printf("Before: %02X\n", rd(addr));

    flash_unlock();
    wr(0x4aaa, 0xa0);
    wr(addr, value);

    int result = flash_wait(addr, value, 1000);

    flash_reset();

    unsigned char actual = rd(addr);

    printf("After: %02X\n", actual);

    if (actual != value)
        result = 1;

    printf("Byte program: %s\n",
           result ? "FAILED" : "OK");

    dump(0x4000, 32);

    select_bank(0, 0);
    select_bank(1, 0);

    return result;
}


static int flash_test_erase(void)
{
    const unsigned int first_bank = 508;
    const unsigned short addr = 0x4000;

    printf("\n[SECTOR ERASE TEST]\n");
    printf("Sector: 134\n");
    printf("Physical range: 7F0000H-7FFFFFH\n");
    printf("Sector size: 65536 bytes\n");

    select_bank(0, 0);
    select_bank(1, 0);
    flash_reset();

    printf("Checking target sector...\n");

    for (unsigned int bank = first_bank;
         bank < first_bank + 4; bank++) {

        select_bank(0, bank);

        for (unsigned int i = 0; i < 0x4000; i++) {

            unsigned int offset =
                (bank - first_bank) * 0x4000 + i;

            unsigned char expected =
                (offset * 37
                 + (offset >> 8) * 13
                 + (offset >> 14) * 71
                 + 0x53) & 0xff;

            unsigned char actual = rd(0x4000 + i);

            if (actual != expected) {
                fprintf(stderr,
                    "ABORT: unexpected sector data\n"
                    "Bank=%u Offset=%04X "
                    "Expected=%02X Actual=%02X\n",
                    bank, i, expected, actual);

                select_bank(0, 0);
                return 1;
            }
        }
    }

    printf("Sector pre-check: OK\n");

    select_bank(0, first_bank);

    printf("Before: %02X\n", rd(addr));

    uint64_t start = monotonic_ms();

    flash_unlock();
    wr(0x4aaa, 0x80);
    flash_unlock();
    wr(addr, 0x30);

    int result = flash_wait(addr, 0xff, 30000);

    uint64_t elapsed = monotonic_ms() - start;

    printf("Erase time: %llu ms\n",
           (unsigned long long)elapsed);

    if (result) {
        fprintf(stderr,
            "Erase failed or timed out. "
            "Do not retry automatically.\n");
        return 1;
    }

    flash_reset();

    printf("After: %02X\n", rd(addr));

    printf("Verifying erased sector...\n");

    for (unsigned int bank = first_bank;
         bank < first_bank + 4; bank++) {

        select_bank(0, bank);

        for (unsigned int i = 0; i < 0x4000; i++) {
            if (rd(0x4000 + i) != 0xff) {
                fprintf(stderr,
                    "Erase verify failed: "
                    "Bank=%u Offset=%04X\n",
                    bank, i);
                result = 1;
                break;
            }
        }

        if (result)
            break;
    }

    printf("Sector erase: %s\n",
           result ? "FAILED" : "OK");

    select_bank(0, 0);
    select_bank(1, 0);

    return result;
}


static int flash_buffer_wait(unsigned short addr,
                             unsigned char expected)
{
    uint64_t start = monotonic_ms();

    while (monotonic_ms() - start < 1000) {
        unsigned char a = rd(addr);
        unsigned char b = rd(addr);

        if (!((a ^ b) & 0x40)) {
            if (b == expected && rd(addr) == expected)
                return 0;
            continue;
        }

        if (b & 0x22) {
            unsigned char c = rd(addr);
            unsigned char d = rd(addr);

            if (!((c ^ d) & 0x40) &&
                d == expected)
                return 0;

            if ((c ^ d) & 0x40) {
                if (d & 0x02) {
                    fprintf(stderr,
                        "Write buffer abort (DQ1)\n");

                    flash_unlock();
                    wr(0x4aaa, 0xf0);
                    return 1;
                }

                if (d & 0x20) {
                    fprintf(stderr,
                        "Write buffer error (DQ5)\n");

                    flash_reset();
                    return 1;
                }
            }
        }
    }

    fprintf(stderr, "Write buffer timeout\n");
    return 1;
}


static uint64_t monotonic_us(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (uint64_t)ts.tv_sec * 1000000
           + ts.tv_nsec / 1000;
}


static unsigned char test_pattern(unsigned int offset)
{
    return (offset * 37
            + (offset >> 8) * 13
            + (offset >> 14) * 71
            + 0x53) & 0xff;
}


/* Erase a sector specified by its physical start address. */
static int flash_erase_sector(
    uint32_t start, uint32_t size)
{
    int valid = 0;

    for (unsigned int r = 0;
         r < geometry.region_count; r++) {

        FlashRegion *region = &geometry.regions[r];

        if (start >= region->start &&
            start < region->start +
                    region->count * region->size &&
            (start - region->start) %
                    region->size == 0 &&
            size == region->size) {
            valid = 1;
            break;
        }
    }

    if (!valid) {
        fprintf(stderr, "Invalid sector range\n");
        return 1;
    }

    uint32_t offset = start & 0x3fff;
    unsigned short addr;

    if (offset >= 0x2000 && offset < 0x3000) {
        select_bank(1, start >> 14);
        addr = 0x8000 + offset;
    }
    else {
        select_bank(0, start >> 14);
        addr = 0x4000 + offset;
    }

    flash_unlock();
    wr(0x4aaa, 0x80);
    flash_unlock();
    wr(addr, 0x30);

    if (flash_wait(addr, 0xff, 30000)) {
        fprintf(stderr,
            "Erase failed at %06XH\n", start);
        return 1;
    }

    flash_reset();

    /* Verify the complete erased sector. */
    unsigned char buffer[256];

    for (uint32_t i = 0; i < size;
         i += sizeof(buffer)) {

        uint32_t count = size - i;

        if (count > sizeof(buffer))
            count = sizeof(buffer);

        flash_read_range(start + i, buffer, count);

        for (uint32_t j = 0; j < count; j++) {
            if (buffer[j] != 0xff) {
                fprintf(stderr,
                    "Erase verify failed at %06XH\n",
                    start + i + j);
                return 1;
            }
        }
    }

    return 0;
}

/* Program one write-buffer block. */
static int flash_program_block(
    uint32_t physical,
    const unsigned char *data,
    uint32_t count)
{
    uint32_t offset = physical & 0x3fff;
    unsigned short addr;

    if (!count ||
        count > geometry.buffer_size ||
        count > 256 ||
        physical >= geometry.size ||
        count > geometry.size - physical ||
        physical % geometry.buffer_size + count >
            geometry.buffer_size ||
        (physical & 0x0fff) + count > 0x1000) {

        fprintf(stderr,
            "Invalid program block at %06XH\n",
            physical);
        return 1;
    }

    /* Never cross an erase-sector boundary. */
    int valid = 0;

    for (unsigned int r = 0;
         r < geometry.region_count; r++) {

        FlashRegion *region = &geometry.regions[r];

        if (physical >= region->start &&
            physical < region->start +
                       region->count * region->size) {

            uint32_t in_sector =
                (physical - region->start) %
                region->size;

            valid = count <=
                    region->size - in_sector;
            break;
        }
    }

    if (!valid)
        return 1;

    /* ASCII16-X mapper register avoidance. */
    if (offset >= 0x2000 && offset < 0x3000) {
        select_bank(1, physical >> 14);
        addr = 0x8000 + offset;
    }
    else {
        select_bank(0, physical >> 14);
        addr = 0x4000 + offset;
    }

    flash_unlock();
    wr(addr, 0x25);
    wr(addr, count - 1);

    for (uint32_t i = 0; i < count; i++)
        wr(addr + i, data[i]);

    wr(addr, 0x29);

    if (flash_buffer_wait(
            addr + count - 1, data[count - 1])) {

        fprintf(stderr,
            "Program failed at %06XH\n",
            physical);
        return 1;
    }

    return 0;
}

static int flash_test_buffer(void)
{
    const uint32_t start = 0x7f0000;
    const uint32_t size = 0x10000;

    static unsigned char actual[0x10000];
    static unsigned char expected[0x10000];

    if (flash_get_geometry())
        return 1;

    flash_print_geometry();

    if (geometry.size != 0x800000 ||
        geometry.buffer_size != 256 ||
        geometry.region_count != 2 ||
        geometry.regions[0].count != 8 ||
        geometry.regions[0].size != 8192 ||
        geometry.regions[1].count != 127 ||
        geometry.regions[1].size != 65536) {

        fprintf(stderr,
            "ABORT: unexpected flash geometry\n");
        return 1;
    }

    printf("\n[GENERIC PROGRAM/ERASE TEST]\n");
    printf("Sector: 134\n");
    printf("Range: 7F0000H-7FFFFFH\n");

    flash_read_range(start, actual, size);

    for (uint32_t i = 0; i < size; i++) {
        if (actual[i] != 0xff) {
            fprintf(stderr,
                "ABORT: test sector is not blank\n");
            goto failed;
        }

        expected[i] = test_pattern(i);
    }

    printf("Sector blank check: OK\n");
    printf("Programming 65536 bytes...\n");

    uint64_t begin = monotonic_us();

    for (uint32_t i = 0; i < size; i += 256) {
        if (flash_program_block(
                start + i, expected + i, 256))
            goto failed;
    }

    uint64_t elapsed = monotonic_us() - begin;

    flash_reset();

    printf("Program time: %.3f ms\n",
           elapsed / 1000.0);

    if (elapsed)
        printf("Program speed: %.2f KiB/s\n",
               64000000.0 / elapsed);

    flash_read_range(start, actual, size);

    if (memcmp(actual, expected, size)) {
        fprintf(stderr, "Program verify failed\n");
        goto failed;
    }

    printf("Full sector program verify: OK\n");

    printf("Erasing test sector...\n");

    begin = monotonic_us();

    if (flash_erase_sector(start, size))
        goto failed;

    elapsed = monotonic_us() - begin;

    printf("Erase + verify time: %.3f ms\n",
           elapsed / 1000.0);

    printf("Sector blank verify: OK\n");
    printf("GENERIC PROGRAM/ERASE TEST OK\n");

    select_bank(0, 0);
    select_bank(1, 0);
    return 0;

failed:
    fprintf(stderr,
        "TEST FAILED - do not retry automatically\n");
    return 1;
}

int main(int argc, char **argv)
{
    int dump_mode = 0;
    int verify_mode = 0;
    int plan_mode = 0;
    int write_mode = 0;
    int test_mode = 0;
    int erase_mode = 0;
    int buffer_mode = 0;
    const char *filename = NULL;
    const char *slot_arg = NULL;

    if (argc >= 2 && strcmp(argv[1], "info") == 0
            && argc <= 3) {
        if (argc == 3)
            slot_arg = argv[2];
    }
    else if (argc >= 2 && argc <= 3
            && strcmp(argv[1], "test-program") == 0) {
        test_mode = 1;

        if (argc == 3)
            slot_arg = argv[2];
    }
    else if (argc >= 2 && argc <= 3
            && strcmp(argv[1], "test-erase") == 0) {
        erase_mode = 1;

        if (argc == 3)
            slot_arg = argv[2];
    }
    else if (argc >= 2 && argc <= 3
            && strcmp(argv[1], "test-buffer") == 0) {
        buffer_mode = 1;

        if (argc == 3)
            slot_arg = argv[2];
    }
    else if (argc >= 3 && argc <= 4
            && strcmp(argv[1], "write") == 0) {
        write_mode = 1;
        filename = argv[2];

        if (argc == 4)
            slot_arg = argv[3];
    }
    else if (argc >= 3 && argc <= 4
            && strcmp(argv[1], "plan") == 0) {
        plan_mode = 1;
        filename = argv[2];

        if (argc == 4)
            slot_arg = argv[3];
    }
    else if (argc >= 3 && argc <= 4
            && strcmp(argv[1], "verify") == 0) {
        verify_mode = 1;
        filename = argv[2];

        if (argc == 4)
            slot_arg = argv[3];
    }
    else if (argc >= 3 && argc <= 4
            && strcmp(argv[1], "dump") == 0) {
        dump_mode = 1;
        filename = argv[2];

        if (argc == 4)
            slot_arg = argv[3];
    }
    else {
        fprintf(stderr,
            "Usage:\n"
            "  %s info [slot]\n"
            "  %s dump filename [slot]\n"
            "  %s verify filename [slot]\n"
            "  %s plan filename [slot]\n"
            "  %s write filename [slot]\n"
            "  %s test-program [slot]\n"
            "  %s test-erase [slot]\n"
            "  %s test-buffer [slot]\n",
            argv[0], argv[0], argv[0], argv[0], argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }

    if (slot_arg) {
        if (strcmp(slot_arg, "0") == 0)
            slot = 0;
        else if (strcmp(slot_arg, "1") == 0)
            slot = 1;
        else
            return 1;
    }

    printf("ASCII-X FLASH v0.15\n");
    printf("SLOT=%d\n", slot);
    if (write_mode)
        printf("WARNING: ROM WRITE MODE\n");
    else if (buffer_mode)
        printf("WARNING: BUFFER PROGRAM TEST\n");
    else if (erase_mode)
        printf("WARNING: SECTOR 134 ERASE TEST\n");
    else if (test_mode)
        printf("WARNING: ONE BYTE PROGRAM TEST\n");
    else
        printf("NO FLASH PROGRAM OR ERASE\n");

    if (setup_io() != 0)
        return 1;

    int result;

    if (buffer_mode)
        result = flash_test_buffer();
    else if (erase_mode)
        result = flash_test_erase();
    else if (test_mode)
        result = flash_test_program();
    else if (write_mode)
        result = flash_plan(filename, 1);
    else if (plan_mode)
        result = flash_plan(filename, 0);
    else if (verify_mode)
        result = flash_verify(filename);
    else if (dump_mode)
        result = flash_dump(filename);
    else
        result = flash_info();

    clear_io();
    return result;
}
