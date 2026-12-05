/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
//image.c -- image loading

#include "quakedef.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
/* Engine paths are UTF-8 (quakefs.c FS_FOpen); without this stbiw hands them
   to the ANSI fopen and a non-ASCII screenshot path fails.  Windows only: the
   header declares a static wchar_t helper it only defines under _WIN32. */
#ifdef _WIN32
#define STBIW_WINDOWS_UTF8
#endif
#include "stb_image_write.h"

#include "q_stdinc.h"

byte *Image_LoadTGA(fshandle_t *f, int *width, int *height);
byte *Image_LoadPCX(fshandle_t *f, int *width, int *height);
byte *Image_LoadImage(const char *name, int *width, int *height);


static char loadfilename[MAX_OSPATH]; //file scope so that error messages can use it

/* Stub implementations for file I/O functions not present in uhexen2 */
static FILE *open_files[16];
static int open_file_count = 0;

int FS_FileOpenWrite(const char *path)
{
	if (open_file_count >= 16)
		return -1;
	open_files[open_file_count] = Sys_fopen(path, "wb");
	if (!open_files[open_file_count])
		return -1;
	return open_file_count++;
}

int FS_FileWrite(int handle, const void *data, int count)
{
	if (handle < 0 || handle >= open_file_count || !open_files[handle])
		return 0;
	return fwrite(data, 1, count, open_files[handle]);
}

void Sys_FileClose(int handle)
{
	if (handle >= 0 && handle < open_file_count && open_files[handle])
	{
		fclose(open_files[handle]);
		open_files[handle] = NULL;
	}
}

typedef struct stdio_buffer_s {
	fshandle_t *f;
	unsigned char buffer[1024];
	int size;
	int pos;
} stdio_buffer_t;

static stdio_buffer_t *Buf_Alloc(fshandle_t *f)
{
	stdio_buffer_t *buf = (stdio_buffer_t *) calloc(1, sizeof(stdio_buffer_t));
	buf->f = f;
	return buf;
}

static void Buf_Free(stdio_buffer_t *buf)
{
	free(buf);
}

static inline int Buf_GetC(stdio_buffer_t *buf)
{
	if (buf->pos >= buf->size)
	{
		buf->size = FS_fread(buf->buffer, 1, sizeof(buf->buffer), buf->f);
		buf->pos = 0;
		
		if (buf->size == 0)
			return EOF;
	}

	return buf->buffer[buf->pos++];
}

/*
============
Image_LoadImage

returns a pointer to hunk allocated RGBA data

TODO: search order: tga png jpg pcx lmp
============
*/
byte *Image_LoadImage (const char *name, int *width, int *height/*, qboolean *malloced*/)
{
	fshandle_t	fh;
	byte		*data;

	//*malloced = false; //for PNG loading

	/*q_snprintf(loadfilename, sizeof(loadfilename), "%s%s.png", prefixes[i], name);
	COM_FOpenFile(loadfilename, &f, NULL);
	if (f)
		return Image_LoadPNG(f, width, height, malloced);*/

	q_snprintf (loadfilename, sizeof(loadfilename), "%s.tga", name);
	if (FS_OpenFileHandle (loadfilename, &fh, NULL) >= 0)
	{
		data = Image_LoadTGA (&fh, width, height);
		if (data)
			return data;
		/* the .tga exists but we cannot decode it -- keep looking rather
		 * than reporting the whole image missing */
	}

	q_snprintf (loadfilename, sizeof(loadfilename), "%s.pcx", name);
	if (FS_OpenFileHandle (loadfilename, &fh, NULL) >= 0)
		return Image_LoadPCX (&fh, width, height);

	return NULL;
}

//==============================================================================
//
//  TGA
//
//==============================================================================

typedef struct targaheader_s {
	unsigned char 	id_length, colormap_type, image_type;
	unsigned short	colormap_index, colormap_length;
	unsigned char	colormap_size;
	unsigned short	x_origin, y_origin, width, height;
	unsigned char	pixel_size, attributes;
} targaheader_t;

#define TARGAHEADERSIZE 18 //size on disk

targaheader_t targa_header;

static int fgetLittleShort (fshandle_t *f)
{
	byte	b1, b2;

	b1 = FS_fgetc(f);
	b2 = FS_fgetc(f);

	return (short)(b1 + b2*256);
}

static int fgetLittleLong (fshandle_t *f)
{
	byte	b1, b2, b3, b4;

	b1 = FS_fgetc(f);
	b2 = FS_fgetc(f);
	b3 = FS_fgetc(f);
	b4 = FS_fgetc(f);

	return b1 + (b2<<8) + (b3<<16) + (b4<<24);
}

/*
============
Image_WriteTGA -- writes RGB or RGBA data to a TGA file

returns true if successful

TODO: support BGRA and BGR formats (since opengl can return them, and we don't have to swap)
============
*/
qboolean Image_WriteTGA (const char *name, byte *data, int width, int height, int bpp, qboolean upsidedown)
{
	int		handle, i, size, temp, bytes;
	char	pathname[MAX_OSPATH];
	byte	header[TARGAHEADERSIZE];

	Sys_mkdir (fs_gamedir_nopath, false); //if we've switched to a nonexistant gamedir, create it now so we don't crash
	q_snprintf (pathname, sizeof(pathname), "%s/%s", fs_gamedir_nopath, name);
	handle = FS_FileOpenWrite (pathname);
	
	if (handle == -1)
		return false;

	memset (header, 0, TARGAHEADERSIZE);
	header[2] = 2; // uncompressed type
	header[12] = width&255;
	header[13] = width>>8;
	header[14] = height&255;
	header[15] = height>>8;
	header[16] = bpp; // pixel size
	if (upsidedown)
		header[17] = 0x20; //upside-down attribute

	// swap red and blue bytes
	bytes = bpp/8;
	size = width*height*bytes;
	for (i=0; i<size; i+=bytes)
	{
		temp = data[i];
		data[i] = data[i+2];
		data[i+2] = temp;
	}

	FS_FileWrite(handle, header, TARGAHEADERSIZE);
	FS_FileWrite(handle, data, size);
	Sys_FileClose (handle);

	return true;
}

/*
=============
Image_LoadTGA
=============
*/
/*
============
Targa_ReadPixel

Read ONE source pixel in whatever format the header declares and expand it to
RGBA.  Factored out of the four places that used to carry their own copy of a
pixel_size switch -- uncompressed, RLE run, RLE literal, and the RLE run's
compiler-warning default -- because widening the format matrix meant editing
all four in step, which is how a decoder acquires a variant it handles in three
places out of four.  Everything below now goes through here.

FORMATS AND THE TWO DECISIONS THEY NEEDED (uhexen2-qqis):

  24 / 32 bit true colour, BGR(A) on disk.  Unchanged.

  15 and 16 bit true colour, A1R5G5B5 little-endian.  Channels are expanded by
  BIT REPLICATION -- (v << 3) | (v >> 2) -- not by a bare shift: a bare shift
  maps 31 to 248 rather than 255, so a white pixel comes out slightly grey and
  a fully-lit skybox face reads as dingy.
  DECISION: at 15 bits the top bit is undefined padding and alpha is always
  opaque.  At 16 bits the top bit is alpha, but ONLY when the header's
  attribute-bits field (attributes & 0x0F) says the file actually carries an
  alpha channel.  Many writers emit 16-bit with that field zero and the top bit
  clear, and honouring the bit unconditionally turns every such image fully
  transparent -- which looks exactly like a broken loader.  Believe the header
  over the bit.

  Grayscale (image types 3 and 11), 8 or 16 bit.
  DECISION: 16-bit grayscale is read as LUMINANCE8 + ALPHA8, not as
  luminance16.  Both readings are defensible from the spec; this one matches
  FTE, which Spoike confirmed on Discord 2026-08-31 ("fte's tga loader has
  16bit type 11 tgas as being luminance8_alpha8 instead of luminance16").
  Content authored against FTE is the content that actually exists, so matching
  FTE is worth more than picking the other reading.
============
*/
static void Targa_ReadPixel (stdio_buffer_t *buf, byte *out)
{
	int	lo, hi;

	switch (targa_header.pixel_size)
	{
	case 8:		/* grayscale */
		out[0] = out[1] = out[2] = Buf_GetC(buf);
		out[3] = 255;
		break;

	case 15:
	case 16:
		lo = Buf_GetC(buf);
		hi = Buf_GetC(buf);
		if (targa_header.image_type == 3 || targa_header.image_type == 11)
		{	/* luminance8 + alpha8, FTE's reading */
			out[0] = out[1] = out[2] = (byte)lo;
			out[3] = (byte)hi;
		}
		else
		{	/* A1R5G5B5 */
			int	v = lo | (hi << 8);
			int	r = (v >> 10) & 0x1f;
			int	g = (v >>  5) & 0x1f;
			int	b =  v        & 0x1f;
			out[0] = (byte)((r << 3) | (r >> 2));
			out[1] = (byte)((g << 3) | (g >> 2));
			out[2] = (byte)((b << 3) | (b >> 2));
			if (targa_header.pixel_size == 16 && (targa_header.attributes & 0x0f))
				out[3] = (v & 0x8000) ? 255 : 0;
			else
				out[3] = 255;
		}
		break;

	case 24:
		out[2] = Buf_GetC(buf);		/* blue  */
		out[1] = Buf_GetC(buf);		/* green */
		out[0] = Buf_GetC(buf);		/* red   */
		out[3] = 255;
		break;

	case 32:
		out[2] = Buf_GetC(buf);
		out[1] = Buf_GetC(buf);
		out[0] = Buf_GetC(buf);
		out[3] = Buf_GetC(buf);
		break;

	default:	/* rejected by the header check; keeps the compiler quiet */
		out[0] = out[1] = out[2] = 0;
		out[3] = 255;
		break;
	}
}

byte *Image_LoadTGA (fshandle_t *fin, int *width, int *height)
{
	int				columns, rows, numPixels;
	byte			*pixbuf;
	int				row, column;
	byte			*targa_rgba;
	int				realrow; //johnfitz -- fix for upside-down targas
	qboolean		upside_down; //johnfitz -- fix for upside-down targas
	stdio_buffer_t	*buf;

	targa_header.id_length = FS_fgetc(fin);
	targa_header.colormap_type = FS_fgetc(fin);
	targa_header.image_type = FS_fgetc(fin);

	targa_header.colormap_index = fgetLittleShort(fin);
	targa_header.colormap_length = fgetLittleShort(fin);
	targa_header.colormap_size = FS_fgetc(fin);
	targa_header.x_origin = fgetLittleShort(fin);
	targa_header.y_origin = fgetLittleShort(fin);
	targa_header.width = fgetLittleShort(fin);
	targa_header.height = fgetLittleShort(fin);
	targa_header.pixel_size = FS_fgetc(fin);
	targa_header.attributes = FS_fgetc(fin);

	/* An unsupported-but-legal targa is not a fatal condition: decline it and
	 * let the caller fall back, the way IMG_LoadTGA already does.  uhexen2-4w4n
	 * made that graceful; uhexen2-qqis is the follow-on that decodes the
	 * variants instead of declining them.
	 *
	 * NOW ACCEPTED: 2/10 (true colour, uncompressed and RLE) at 15, 16, 24 or
	 * 32 bits, and 3/11 (grayscale, uncompressed and RLE) at 8 or 16.
	 * STILL DECLINED: 1/9, the colour-mapped types, which need the palette
	 * read and applied rather than a wider pixel reader -- a different job, and
	 * one no content in this tree is asking for.  Anything else is declined the
	 * same way it always was. */
	if (targa_header.image_type != 2 && targa_header.image_type != 10 &&
	    targa_header.image_type != 3 && targa_header.image_type != 11)
	{
		Con_Printf ("Image_LoadTGA: %s is targa type %d (only 2/3/10/11 supported), skipped\n",
			    loadfilename, targa_header.image_type);
		FS_fclose (fin);
		return NULL;
	}

	if (targa_header.colormap_type != 0)
	{
		Con_Printf ("Image_LoadTGA: %s is colour-mapped, skipped\n", loadfilename);
		FS_fclose (fin);
		return NULL;
	}

	if (targa_header.image_type == 3 || targa_header.image_type == 11)
	{
		if (targa_header.pixel_size != 8 && targa_header.pixel_size != 16)
		{
			Con_Printf ("Image_LoadTGA: %s is %d-bit grayscale (only 8 or 16), skipped\n",
				    loadfilename, targa_header.pixel_size);
			FS_fclose (fin);
			return NULL;
		}
	}
	else if (targa_header.pixel_size != 15 && targa_header.pixel_size != 16 &&
		 targa_header.pixel_size != 24 && targa_header.pixel_size != 32)
	{
		Con_Printf ("Image_LoadTGA: %s is %d-bit (only 15/16/24/32), skipped\n",
			    loadfilename, targa_header.pixel_size);
		FS_fclose (fin);
		return NULL;
	}

	columns = targa_header.width;
	rows = targa_header.height;

	if (columns <= 0 || rows <= 0)
	{
		Con_Printf ("Image_LoadTGA: %s has bogus dimensions %dx%d, skipped\n", loadfilename, columns, rows);
		FS_fclose (fin);
		return NULL;
	}

	numPixels = columns * rows;
	upside_down = !(targa_header.attributes & 0x20); //johnfitz -- fix for upside-down targas

	targa_rgba = (byte *) Hunk_Alloc (numPixels*4);

	if (targa_header.id_length != 0)
		FS_fseek(fin, targa_header.id_length, SEEK_CUR);  // skip TARGA image comment

	buf = Buf_Alloc(fin);

	if (targa_header.image_type==2 || targa_header.image_type==3) // Uncompressed
	{
		for(row=rows-1; row>=0; row--)
		{
			//johnfitz -- fix for upside-down targas
			realrow = upside_down ? row : rows - 1 - row;
			pixbuf = targa_rgba + realrow*columns*4;
			//johnfitz
			for(column=0; column<columns; column++)
			{
				Targa_ReadPixel (buf, pixbuf);
				pixbuf += 4;
			}
		}
	}
	else // Runlength encoded (types 10 and 11)
	{
		unsigned char packetHeader,packetSize,j;
		byte	rle_pixel[4];
		for(row=rows-1; row>=0; row--)
		{
			//johnfitz -- fix for upside-down targas
			realrow = upside_down ? row : rows - 1 - row;
			pixbuf = targa_rgba + realrow*columns*4;
			//johnfitz
			for(column=0; column<columns; )
			{
				packetHeader=Buf_GetC(buf);
				packetSize = 1 + (packetHeader & 0x7f);
				if (packetHeader & 0x80) // run-length packet
				{
					Targa_ReadPixel (buf, rle_pixel);

					for(j=0;j<packetSize;j++)
					{
						*pixbuf++=rle_pixel[0];
						*pixbuf++=rle_pixel[1];
						*pixbuf++=rle_pixel[2];
						*pixbuf++=rle_pixel[3];
						column++;
						if (column==columns) // run spans across rows
						{
							column=0;
							if (row>0)
								row--;
							else
								goto breakOut;
							//johnfitz -- fix for upside-down targas
							realrow = upside_down ? row : rows - 1 - row;
							pixbuf = targa_rgba + realrow*columns*4;
							//johnfitz
						}
					}
				}
				else // non run-length packet
				{
					for(j=0;j<packetSize;j++)
					{
						Targa_ReadPixel (buf, pixbuf);
						pixbuf += 4;
						column++;
						if (column==columns) // pixel packet run spans across rows
						{
							column=0;
							if (row>0)
								row--;
							else
								goto breakOut;
							//johnfitz -- fix for upside-down targas
							realrow = upside_down ? row : rows - 1 - row;
							pixbuf = targa_rgba + realrow*columns*4;
							//johnfitz
						}
					}
				}
			}
			breakOut:;
		}
	}

	Buf_Free(buf);
	FS_fclose(fin);

	*width = (int)(targa_header.width);
	*height = (int)(targa_header.height);
	return targa_rgba;
}

//==============================================================================
//
//  PCX
//
//==============================================================================

typedef struct
{
    char			signature;
    char			version;
    char			encoding;
    char			bits_per_pixel;
    unsigned short	xmin,ymin,xmax,ymax;
    unsigned short	hdpi,vdpi;
    byte			colortable[48];
    char			reserved;
    char			color_planes;
    unsigned short	bytes_per_line;
    unsigned short	palette_type;
    char			filler[58];
} pcxheader_t;

/*
============
Image_LoadPCX
============
*/
byte *Image_LoadPCX (fshandle_t *f, int *width, int *height)
{
	pcxheader_t	pcx;
	int			x, y, w, h, readbyte, runlength, start;
	byte		*p, *data;
	byte		palette[768];
	stdio_buffer_t  *buf;

	/* fshandle_t positions are relative to the start of the member, so the
	 * old "remember ftell() because a pak member does not begin at 0" dance
	 * is gone -- offset 0 is the start of the pcx on every backing. */
	start = 0;

	FS_fread(&pcx, sizeof(pcx), 1, f);
	pcx.xmin = (unsigned short)LittleShort (pcx.xmin);
	pcx.ymin = (unsigned short)LittleShort (pcx.ymin);
	pcx.xmax = (unsigned short)LittleShort (pcx.xmax);
	pcx.ymax = (unsigned short)LittleShort (pcx.ymax);
	pcx.bytes_per_line = (unsigned short)LittleShort (pcx.bytes_per_line);

	/* Same contract as Image_LoadTGA above: decline, do not abort. */
	if (pcx.signature != 0x0A)
	{
		Con_Printf ("Image_LoadPCX: '%s' is not a valid PCX file, skipped\n", loadfilename);
		FS_fclose (f);
		return NULL;
	}

	if (pcx.version != 5)
	{
		Con_Printf ("Image_LoadPCX: '%s' is version %i, should be 5, skipped\n", loadfilename, pcx.version);
		FS_fclose (f);
		return NULL;
	}

	if (pcx.encoding != 1 || pcx.bits_per_pixel != 8 || pcx.color_planes != 1)
	{
		Con_Printf ("Image_LoadPCX: '%s' has wrong encoding or bit depth, skipped\n", loadfilename);
		FS_fclose (f);
		return NULL;
	}

	w = pcx.xmax - pcx.xmin + 1;
	h = pcx.ymax - pcx.ymin + 1;

	if (w <= 0 || h <= 0)
	{
		Con_Printf ("Image_LoadPCX: '%s' has bogus dimensions %dx%d, skipped\n", loadfilename, w, h);
		FS_fclose (f);
		return NULL;
	}

	data = (byte *) Hunk_Alloc((w*h+1)*4); //+1 to allow reading padding byte on last line

	//load palette
	FS_fseek (f, start + FS_filelength(f) - 768, SEEK_SET);
	FS_fread(palette, 1, 768, f);

	//back to start of image data
	FS_fseek (f, start + sizeof(pcx), SEEK_SET);

	buf = Buf_Alloc(f);

	for (y=0; y<h; y++)
	{
		p = data + y * w * 4;

		for (x=0; x<(pcx.bytes_per_line); ) //read the extra padding byte if necessary
		{
			readbyte = Buf_GetC(buf);

			if(readbyte >= 0xC0)
			{
				runlength = readbyte & 0x3F;
				readbyte = Buf_GetC(buf);
			}
			else
				runlength = 1;

			while(runlength--)
			{
				p[0] = palette[readbyte*3];
				p[1] = palette[readbyte*3+1];
				p[2] = palette[readbyte*3+2];
				p[3] = 255;
				p += 4;
				x++;
			}
		}
	}

	Buf_Free(buf);
	FS_fclose(f);

	*width = w;
	*height = h;
	return data;
}

//==============================================================================
//
//  STB_IMAGE_WRITE
//
//==============================================================================

static byte *CopyFlipped(const byte *data, int width, int height, int bpp)
{
	int	y, rowsize;
	byte	*flipped;

	rowsize = width * (bpp / 8);
	flipped = (byte *) malloc(height * rowsize);
	if (!flipped)
		return NULL;

	for (y=0; y<height; y++)
	{
		memcpy(&flipped[y * rowsize], &data[(height - 1 - y) * rowsize], rowsize);
	}
	return flipped;
}

/*
============
Image_WriteJPG -- writes using stb_image_write

`name' is a full filesystem path and the caller owns creating the directory.
QuakeSpasm prefixes com_gamedir here, but this engine's fs_gamedir_nopath holds
only the gamedir *name* ("data1"), so prefixing it wrote CWD-relative.

returns true if successful
============
*/
qboolean Image_WriteJPG (const char *name, byte *data, int width, int height, int bpp, int quality, qboolean upsidedown)
{
	unsigned error;
	byte	*flipped;
	int	bytes_per_pixel;

	if (!(bpp == 32 || bpp == 24))
		Sys_Error ("bpp not 24 or 32");

	bytes_per_pixel = bpp / 8;

	if (!upsidedown)
	{
		flipped = CopyFlipped (data, width, height, bpp);
		if (!flipped)
			return false;
	}
	else
		flipped = data;

	error = stbi_write_jpg (name, width, height, bytes_per_pixel, flipped, quality);
	if (!upsidedown)
		free (flipped);

	return (error != 0);
}

/*
============
Image_WritePNG -- writes using stb_image_write

Same full-path contract as Image_WriteJPG.

returns true if successful
============
*/
qboolean Image_WritePNG (const char *name, byte *data, int width, int height, int bpp, qboolean upsidedown)
{
	unsigned error;
	byte	*flipped;
	int	bytes_per_pixel;

	if (!(bpp == 32 || bpp == 24))
		Sys_Error ("bpp not 24 or 32");

	bytes_per_pixel = bpp / 8;

	if (!upsidedown)
	{
		flipped = CopyFlipped (data, width, height, bpp);
		if (!flipped)
			return false;
	}
	else
		flipped = data;

	error = stbi_write_png (name, width, height, bytes_per_pixel, flipped,
							width * bytes_per_pixel);
	if (!upsidedown)
		free (flipped);

	return (error != 0);
}
