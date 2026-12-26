/* SPDX-License-Identifier: GPL-2.0-or-later
 * Renderer storage and callbacks for the shared IDSP reader in cl_content.rs. */
#ifndef H2_CL_SPRITE_H
#define H2_CL_SPRITE_H

typedef struct {
	size_t pos, pixels;
	int kind, width, height, count, sync;
	float beam;
	int radius, half_height, slot, frame_type, group, member, number;
	int up, down, left, right;
} sprite_load_t;

typedef enum {
	SPR_HEADER, SPR_BEGIN_GROUP, SPR_FRAME, SPR_DONE, SPR_BAD_VERSION,
	SPR_BAD_COUNT, SPR_BAD_GROUP, SPR_BAD_INTERVAL, SPR_TRUNCATED
} sprite_step_t;

extern sprite_step_t HW_LoadSprite (sprite_load_t *, const byte *, size_t, float *);

static void Mod_LoadSpriteModel (qmodel_t *mod, const byte *buffer, long filesize)
{
	sprite_load_t s = {0};
	msprite_t *sprite = NULL;
	mspritegroup_t *group = NULL;
	float *intervals = NULL;
#ifdef GLQUAKE
	const qboolean reload = spr_reload_only;
	const char *tag = loadname;
#else
	const qboolean reload = false;
	const char *tag = mod->name;
#endif
	for (;;)
	{
		sprite_step_t step = HW_LoadSprite (&s, buffer, (size_t)filesize, intervals);
		intervals = NULL;
		switch (step)
		{
		case SPR_HEADER:
			if (reload && mod->cache.data)
				sprite = (msprite_t *)mod->cache.data;
			else
			{
				sprite = Hunk_AllocName (sizeof(*sprite) + (s.count - 1) * sizeof(sprite->frames[0]), tag);
				mod->cache.data = sprite;
#ifdef GLQUAKE
				mod->cache_is_hunk = true;
#endif
			}
			sprite->type = s.kind;
			sprite->maxwidth = s.width;
			sprite->maxheight = s.height;
			sprite->beamlength = s.beam;
			sprite->numframes = mod->numframes = s.count;
			mod->synctype = (synctype_t)s.sync;
			mod->mins[0] = mod->mins[1] = -s.radius;
			mod->maxs[0] = mod->maxs[1] = s.radius;
			mod->mins[2] = -s.half_height;
			mod->maxs[2] = s.half_height;
#ifndef GLQUAKE
			mod->flags = 0;
#endif
			break;
		case SPR_BEGIN_GROUP:
			sprite->frames[s.slot].type = (spriteframetype_t)s.frame_type;
			group = (mspritegroup_t *)sprite->frames[s.slot].frameptr;
			if (!reload || !group)
			{
				group = Hunk_AllocName (sizeof(*group) + (s.group - 1) * sizeof(group->frames[0]), loadname);
				sprite->frames[s.slot].frameptr = (mspriteframe_t *)group;
			}
			group->numframes = s.group;
			if (!reload || !group->intervals)
				group->intervals = Hunk_AllocName (s.group * sizeof(float), loadname);
			intervals = group->intervals;
			break;
		case SPR_FRAME:
		{
			mspriteframe_t **slot, *frame;
			int size = sizeof(*frame);
#ifndef GLQUAKE
			size += s.pos - s.pixels;
#endif
			if (s.group)
				slot = &group->frames[s.member];
			else
			{
				sprite->frames[s.slot].type = SPR_SINGLE;
				slot = &sprite->frames[s.slot].frameptr;
			}
			if (!reload || !*slot)
				*slot = Hunk_AllocName (size, loadname);
			frame = *slot;
			frame->width = s.width;
			frame->height = s.height;
			frame->up = s.up;
			frame->down = s.down;
			frame->left = s.left;
			frame->right = s.right;
#ifdef GLQUAKE
			frame->indexed = true;
			frame->pending_frame = s.number;
			if (!r_texture_streaming.integer || !r_external_textures.integer)
				Mod_EnsureSpriteFrame (mod->name, frame);
			if (frame->indexed)
			{
				char name[MAX_QPATH];
				q_snprintf (name, sizeof(name), "%s_%i", mod->name, s.number);
				frame->gl_texturenum = GL_LoadTexture (name, (byte *)buffer + s.pixels,
					s.width, s.height, TEX_MIPMAP | TEX_ALPHA |
					(Mod_UsesQuakePalette (mod) ? TEX_QUAKE_PALETTE : TEX_HOLEY));
			}
#else
			memcpy (frame->pixels, buffer + s.pixels, s.pos - s.pixels);
#endif
			break;
		}
		case SPR_DONE:
			mod->type = mod_sprite;
			return;
		case SPR_BAD_VERSION:
			Sys_Error ("%s has wrong version number (%i should be %i)", mod->name, s.kind, SPRITE_VERSION);
		case SPR_BAD_COUNT:
			Sys_Error ("%s: Invalid # of frames: %d", __thisfunc__, s.count);
		case SPR_BAD_GROUP:
			sprite->frames[s.slot].type = (spriteframetype_t)s.frame_type;
			Sys_Error ("Mod_LoadSpriteGroup: Invalid # of group frames: %d", s.group);
		case SPR_BAD_INTERVAL:
			Sys_Error ("Mod_LoadSpriteGroup: interval <= 0");
		case SPR_TRUNCATED:
			Sys_Error ("%s: truncated sprite %s", __thisfunc__, mod->name);
		}
	}
}
#endif
