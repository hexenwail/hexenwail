/* Shared image and GL fixtures for the standalone MD3 and MD5 loaders.
 * Only the named skin exists, so a model fallback must move all its maps. */
static const char *stub_skin;
static int stub_sidecars;
static qboolean stub_orm;
static int material_probes;
cvar_t r_materialmaps;
cvar_t r_texture_streaming;
static int skin_probes;
GLuint gl_solid_white_texture = 1;

byte *IMG_LoadExternalTexture (const char *name, int *w, int *h, qboolean *a)
{
	skin_probes++;
	if (!stub_skin || strcmp(name, stub_skin)) return NULL;
	*w = *h = 1; *a = false;
	return (byte *) calloc(1, 4);
}

static qboolean sidecar (const char *name, imgreplace_t *out, int texture)
{
	if (!stub_sidecars || !stub_skin || strcmp(name, stub_skin)) return false;
	memset(out, 0, sizeof(*out));
	out->width = texture;
	return true;
}

qboolean IMG_LoadReplacementGlow (const char *name, const char *modelname, imgreplace_t *out)
{
	(void)modelname;
	return sidecar(name, out, 3);
}
qboolean IMG_LoadReplacementNormal (const char *name, const char *modelname, imgreplace_t *out)
{
	(void)modelname;
	material_probes++;
	return sidecar(name, out, 4);
}
qboolean IMG_LoadReplacementSpecular (const char *name, const char *modelname,
				     imgreplace_t *out, qboolean *orm)
{
	(void)modelname;
	material_probes++;
	*orm = stub_orm && stub_sidecars;
	return sidecar(name, out, *orm ? 6 : 5);
}
/* The _reflect mask (#31) is a whole name, not a suffix the search adds. */
qboolean IMG_LoadReplacement (const char *name, const char *modelname,
			      qboolean allow_compressed, imgreplace_t *out)
{
	char want[MAX_QPATH];
	(void)modelname; (void)allow_compressed;
	if (!stub_sidecars || !stub_skin) return false;
	q_snprintf(want, sizeof(want), "%s_reflect", stub_skin);
	if (strcmp(name, want)) return false;
	memset(out, 0, sizeof(*out));
	out->width = 7;
	return true;
}
void IMG_FreeReplacement (imgreplace_t *r) { (void)r; }
GLuint GL_LoadTexture (const char *id, byte *data, int w, int h, int flags)
{ (void)id; (void)data; (void)w; (void)h; (void)flags; return 2; }
GLuint GL_LoadReplacement (const char *id, const struct imgreplace_s *r, int flags)
{
	char expected[MAX_QPATH];
	const char *suffix = r->width == 3 ? "_fb" : r->width == 4 ? "_norm" :
			     r->width == 6 ? "_orm" : r->width == 7 ? "_reflect" : "_gloss";
	q_snprintf(expected, sizeof(expected), "%s%s", stub_skin, suffix);
	if (strcmp(id, expected) || !(flags & TEX_MIPMAP)) return 0;
	if (r->width == 4 && !(flags & TEX_ALPHA)) return 0;
	return r->width;
}

static void check_skin (const aliashdr_t *hdr, int tex, int glow, int norm, int gloss)
{
	int i;
	for (i = 0; i < 4; i++)
	{
		check_i("texture", hdr->gl_texturenum[0][i], tex);
		check_i("glow", hdr->gl_fb_texturenum[0][i], glow);
		check_i("normal", hdr->gl_norm_texturenum[0][i], norm);
		check_i("specular", hdr->gl_gloss_texturenum[0][i], gloss);
		check_i("ORM", hdr->gl_orm[0][i], gloss == 6);
		/* the reflection mask rides r_materialmaps with the normal map */
		check_i("reflect", hdr->gl_reflect_texturenum[0][i], norm ? 7 : 0);
	}
}

static void check_streamed_skin (aliashdr_t *hdr, const char *modelname, int probes)
{
	check_i("no precache lookup", skin_probes, 0);
	check_i("no precache sidecars", material_probes, 0);
	check_i("numskins", hdr->numskins, 1);
	Mod_EnsureMeshSkin(hdr, modelname);
	check_skin(hdr, 2, 3, 4, 6);
	Mod_EnsureMeshSkin(hdr, modelname);
	check_i("single resolution", skin_probes, probes);
	check_i("one pair of sidecars", material_probes, 2);

	/* Restart with the skin removed. A miss must replace every old slot
	 * and must not issue another search on subsequent frames. */
	stub_skin = NULL;
	Mod_LoadMeshSkin(hdr, modelname, NULL);
	check_i("no restart lookup", skin_probes, probes);
	Mod_EnsureMeshSkin(hdr, modelname);
	Mod_EnsureMeshSkin(hdr, modelname);
	check_skin(hdr, 1, 0, 0, 0);
	check_i("single miss", skin_probes, 2 * probes);
	r_texture_streaming.integer = 0;
}
