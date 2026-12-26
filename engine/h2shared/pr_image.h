/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef H2_PR_IMAGE_H
#define H2_PR_IMAGE_H

void VM_DecodeHeader (dprograms_t *p);
void VM_DecodeDefs (const ddef_v6_t *src, ddef_t *out, int count);
void VM_DecodeStatements (const dstatement_v6_t *src, dstatement_t *out, int count);
void VM_DecodeTables (dprograms_t *p, float *globals);
int VM_NextPrecache (const dprograms_t *header, const dstatement_t *code,
		     const dfunction_t *functions, const float *globals, int builtins, int *next, int *arg);

typedef struct {
	void *live;
	size_t offset, bytes;
} pr_binding_t;
void VM_TransferImage (void *state, const pr_binding_t *bindings, size_t count, int restore);

#endif
