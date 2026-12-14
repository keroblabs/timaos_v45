#include "system.h"
#include "std_driver.h"

#ifdef TIMA_HOST_DISK_IMAGE

#define DISK_SECTORS 32768u
#define DISK_BYTES (DISK_SECTORS * MSD_BLOCK_SIZE)

static bool_t disk_ready;

static int disk_init(void)
{
    FILE * image = fopen(TIMA_HOST_DISK_IMAGE, "r+b");
    disk_ready = FALSE;
    if (image == NULL) return 1;

    bool_t valid = fseek(image, 0, SEEK_END) == 0 && ftell(image) >= (long)DISK_BYTES;
    if (fclose(image) != 0 || !valid) return 1;

    disk_ready = TRUE;
    return 0;
}

static FILE * open_transfer(uint64_t address, uint32_t size, const char * mode)
{
    if (!disk_ready || address > DISK_BYTES || size > DISK_BYTES - address) return NULL;

    FILE * image = fopen(TIMA_HOST_DISK_IMAGE, mode);
    if (image != NULL && fseek(image, (long)address, SEEK_SET) != 0)
    {
        fclose(image);
        return NULL;
    }
    return image;
}

static int disk_read(uint64_t address, uint8_t * buffer, uint32_t size)
{
    FILE * image = open_transfer(address, size, "rb");
    if (image == NULL) return 1;

    bool_t complete = fread(buffer, 1, size, image) == size;
    return fclose(image) == 0 && complete ? 0 : 1;
}

static int disk_write(uint64_t address, const uint8_t * buffer, uint32_t size)
{
    FILE * image = open_transfer(address, size, "r+b");
    if (image == NULL) return 1;

    bool_t complete = fwrite(buffer, 1, size, image) == size;
    return fclose(image) == 0 && complete ? 0 : 1;
}

static msd_driver_t disk = {
    .init = disk_init,
    .read_block = disk_read,
    .write_block = disk_write,
    .page_count = DISK_SECTORS,
};

static const device_data_t flash_device = {
    .name = "flash",
    .p_api = &disk,
    .api_type = DEVICE_API_MSD,
};
DECLARE_DEVICE_SECTION(flash_device);

#endif // TIMA_HOST_DISK_IMAGE
