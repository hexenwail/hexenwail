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

void HWCL_RequestNextDownload (hwcl_dltype_t list);
/* Zero size opens only. Return the byte count or -1 on open failure. */
int HWCL_WriteBlock (int offset, int size);
void HWCL_InstallDownload (void);

#endif
