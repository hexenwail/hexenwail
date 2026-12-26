/* SPDX-License-Identifier: GPL-2.0-or-later */
static const char *__WSAE_StrError(int err)
{
	static char text[40];
	snprintf(text, sizeof(text), "Winsock error %d", err);
	return text;
}
