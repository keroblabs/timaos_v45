#include "system.h"
#include "std_driver.h"
#include "debug.h"
#include "ff.h"
#include "heap.h"

#include <assert.h>

#define HOST_IMAGE_SIZE (16L * 1024L * 1024L)
#define REGION_OFFSET (3u * MSD_BLOCK_SIZE)
#define REGION_SECTORS 1024u

static uint8_t region[REGION_OFFSET + REGION_SECTORS * MSD_BLOCK_SIZE];
static unsigned region_inits;
static unsigned region_closes;
static bool_t region_available = TRUE;
static bool_t fail_write;
static BYTE work[4u * MSD_BLOCK_SIZE];
static bool_t ran_tests;

int debug_printk(const char * format, ...)
{
    (void)format;
    return 0;
}

void _cpu_disable_irq(void)
{
}

void _cpu_enable_irq(void)
{
}

static void check_region(uint64_t address, uint32_t size)
{
    assert(address >= REGION_OFFSET && address <= sizeof(region));
    assert((address - REGION_OFFSET) % MSD_BLOCK_SIZE == 0);
    assert(size != 0 && size % MSD_BLOCK_SIZE == 0 && size <= sizeof(region) - address);
}

static int region_init(void)
{
    region_inits++;
    return region_available ? 0 : 1;
}

static uint32_t region_count(void)
{
    return REGION_SECTORS;
}

static int region_read(uint64_t address, uint8_t * data, uint32_t size)
{
    check_region(address, size);
    memcpy(data, region + address, size);
    return 0;
}

static int region_write(uint64_t address, const uint8_t * data, uint32_t size)
{
    check_region(address, size);
    if (fail_write) return 1;
    memcpy(region + address, data, size);
    return 0;
}

static void region_close(uint32_t index)
{
    assert(index == 0);
    region_closes++;
}

static msd_driver_t region_api = {
    .init = region_init,
    .read_block = region_read,
    .write_block = region_write,
    .get_block_count = region_count,
    .addr_offset = REGION_OFFSET,
};
static const device_data_t region_device = {
    .name = "region",
    .disable = region_close,
    .p_api = &region_api,
    .api_type = DEVICE_API_MSD,
};
DECLARE_DEVICE_SECTION(region_device);

static msd_driver_t readonly_api = {
    .init = region_init,
    .read_block = region_read,
    .page_count = REGION_SECTORS,
    .addr_offset = REGION_OFFSET,
};
static const device_data_t readonly_device = {
    .name = "readonly",
    .p_api = &readonly_api,
    .api_type = DEVICE_API_MSD,
};
DECLARE_DEVICE_SECTION(readonly_device);

static unsigned unrelated_api;
static const device_data_t unrelated_device = {.name = "unrelated", .p_api = &unrelated_api};
DECLARE_DEVICE_SECTION(unrelated_device);

static void test_file_image(void)
{
    static const char filepath[] = "/dev/flash/LOGS/capture-samples.bin";
    static const char alias[] = "/flash/LOGS/capture-samples.bin";
    static const MKFS_PARM format = {.fmt = FM_ANY | FM_SFD};
    FATFS fs;
    FIL file;
    device_t handle;
    assert(device_open("/dev/flash", &handle));
    assert(handle.device_ptr->api_type == DEVICE_API_MSD && device_get_api(&handle) != NULL);
    device_close(&handle);
    assert(f_mount(&fs, "/dev/unrelated", 1) == FR_INVALID_DRIVE);
    assert(f_mount(&fs, "/dev/missing", 1) == FR_INVALID_DRIVE);
    assert(f_mkfs("/dev/flash/LOGS", &format, work, sizeof(work)) == FR_INVALID_NAME);
    assert(f_mkfs("/dev/flash", &format, work, sizeof(work)) == FR_OK);
    assert(f_open(&file, alias, FA_READ) == FR_INVALID_DRIVE);

    assert(f_mount(&fs, "/dev/flash", 1) == FR_OK);
    assert(f_mkdir("/flash/LOGS") == FR_OK);
    assert(f_chdir("/flash/LOGS") == FR_OK);
    char cwd[32];
    assert(f_getcwd(cwd, sizeof(cwd)) == FR_OK && strcmp(cwd, "/dev/flash/LOGS") == 0);

    uint8_t sent[3u * MSD_BLOCK_SIZE + 17u];
    uint8_t received[sizeof(sent)];
    for (size_t i = 0; i < sizeof(sent); i++) sent[i] = (uint8_t)(i % 251u);
    UINT count;
    assert(f_open(&file, "0:/LOGS/capture-samples.bin", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
    assert(f_write(&file, sent, sizeof(sent), &count) == FR_OK && count == sizeof(sent));
    assert(f_close(&file) == FR_OK);
    assert(f_unmount("/dev/flash") == FR_OK);
    assert(f_open(&file, filepath, FA_READ) == FR_INVALID_DRIVE);

    assert(f_mount(&fs, "/dev/flash/", 1) == FR_OK);
    assert(f_open(&file, "/flash2/LOGS/capture-samples.bin", FA_READ) == FR_INVALID_DRIVE);
    assert(f_open(&file, alias, FA_READ) == FR_OK);
    assert(f_read(&file, received, sizeof(received), &count) == FR_OK && count == sizeof(received));
    assert(memcmp(sent, received, sizeof(sent)) == 0);
    assert(f_close(&file) == FR_OK);
    assert(f_unmount("/flash") == FR_OK);
    assert(f_open(&file, filepath, FA_READ) == FR_INVALID_DRIVE);
    assert(f_open(&file, alias, FA_READ) == FR_INVALID_DRIVE);
}

static void test_region(void)
{
    FATFS flash;
    FATFS fs;
    FIL file;
    assert(f_mount(&flash, "/dev/flash", 1) == FR_OK);
    fail_write = TRUE;
    assert(f_mkfs("/dev/region", NULL, work, sizeof(work)) == FR_DISK_ERR && region_closes == 1);
    fail_write = FALSE;
    assert(f_mkfs("/dev/region", NULL, work, sizeof(work)) == FR_OK && region_closes == 2);

    unsigned inits = region_inits;
    region_available = FALSE;
    assert(f_mount(&fs, "/dev/region", 0) == FR_OK && region_inits == inits);
    assert(f_open(&file, "/dev/region/message.txt", FA_CREATE_ALWAYS | FA_WRITE) == FR_NOT_READY);
    region_available = TRUE;
    assert(f_open(&file, "/dev/region/message.txt", FA_CREATE_ALWAYS | FA_WRITE) == FR_OK);
    assert(f_close(&file) == FR_OK);
    assert(f_unmount("/region") == FR_OK && region_closes == 3);

    assert(f_mount(&fs, "/dev/readonly", 1) == FR_OK);
    assert(f_open(&file, "/dev/readonly/message.txt", FA_READ) == FR_OK);
    assert(f_close(&file) == FR_OK);
    assert(f_open(&file, "/dev/readonly/message.txt", FA_WRITE) == FR_WRITE_PROTECTED);
    assert(f_unmount("/dev/readonly") == FR_OK);
    assert(f_open(&file, "/dev/flash/LOGS/capture-samples.bin", FA_READ) == FR_OK);
    assert(f_close(&file) == FR_OK);
    assert(f_unmount("/dev/flash") == FR_OK);
}

static void run_tests(void)
{
    uint32_t heap_used = heap_in_use();
    test_file_image();
    test_region();
    assert(heap_in_use() == heap_used);
    ran_tests = TRUE;
    System_PowerDown();
}
DECLARE_APPLICATION_SECTION(run_tests);

int main(void)
{
    FILE * image = fopen(TIMA_HOST_DISK_IMAGE, "wbx");
    if (image == NULL)
    {
        perror("creating new FatFs test image");
        return EXIT_FAILURE;
    }
    if (fseek(image, HOST_IMAGE_SIZE - 1L, SEEK_SET) != 0 || fputc(0, image) == EOF)
    {
        perror("sizing FatFs test image");
        fclose(image);
        return EXIT_FAILURE;
    }
    if (fclose(image) != 0)
    {
        perror("closing FatFs test image");
        return EXIT_FAILURE;
    }
    system_Startup();
    assert(ran_tests);
    puts("FatFs TIMA storage tests passed");
    return EXIT_SUCCESS;
}
