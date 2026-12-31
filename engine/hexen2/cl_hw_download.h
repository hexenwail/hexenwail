/* HexenWorld download actions shared with cl_hw_serverdata.rs. */
#ifndef HX2_CL_HW_DOWNLOAD_H
#define HX2_CL_HW_DOWNLOAD_H

typedef enum
{
	hwcl_dl_none,
	hwcl_dl_sound,
	hwcl_dl_model,
	hwcl_dl_skin
} hwcl_dltype_t;

typedef enum
{
	HWCL_BLOCK_IGNORE, HWCL_BLOCK_REFUSED, HWCL_BLOCK_OVERRUN, HWCL_BLOCK_EMPTY,
	HWCL_BLOCK_LIMIT, HWCL_BLOCK_MORE, HWCL_BLOCK_COMPLETE,
	HWCL_BLOCK_SHORT_HEADER, HWCL_BLOCK_OPEN_ERROR, HWCL_BLOCK_WRITE_ERROR
} hwcl_block_t;

typedef struct
{
	hwcl_block_t kind;
	int size, percent, payload;
	long total;
} hwcl_download_packet_t;

void HWCL_RequestNextDownload (hwcl_dltype_t list);
/* Zero size opens only. Return the byte count or -1 on open failure. */
int HWCL_WriteBlock (int offset, int size);
void HWCL_ApplyDownload (hwcl_download_packet_t packet);
void HWCL_InstallDownload (void);

#endif
