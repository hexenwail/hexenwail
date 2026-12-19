/* localization.h -- the 2021 Quake rerelease's `$' strings (#1291).
 * Ironwail's LOC_* (Quake/common.h), for the Quake VM only. */

#ifndef LOCALIZATION_H
#define LOCALIZATION_H

void LOC_Init (void);
	/* registers quake_language, Ironwail's `language' (auto, english,
	 * french, german, italian, spanish) */
const char *LOC_GetString (const char *key);
	/* "$key" from the mounted rerelease's loc_<language>.txt, else key */
qboolean LOC_HasPlaceholders (const char *str);
	/* {} or {N} in str, and a table loaded */
size_t LOC_Format (const char *format, const char *(*getarg) (int idx, void *userdata),
		   void *userdata, char *out, size_t len);
	/* each {} / {N} replaced by getarg(N); returns the length written */

#endif /* LOCALIZATION_H */
