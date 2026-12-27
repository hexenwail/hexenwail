/* SPDX-License-Identifier: GPL-2.0-or-later
 * Shared between the C-only oracle and the production-archive replay.
 * Hash the event stream and raw snapshots while they are still available.
 * In particular, a slot can be replaced again later in the same case. */
#define CASES 200000
#define BATCH 250
#ifdef GENERATE
enum { PRIMARY, FAST, NSIDES };
#else
enum { PRIMARY, NSIDES };
#endif

static uint64_t digest;

static void mix (uint64_t x)
{
	digest = (digest ^ x) * UINT64_C(1099511628211);
}

/* Word-at-a-time FNV, four lanes for the multi-megabyte svs images. */
static void record (const void *src, size_t n)
{
	const byte *p = src;
	uint64_t lane[4] = { 0 };

	mix (n);
	while (n >= sizeof lane)
	{
		uint64_t words[4];
		memcpy (words, p, sizeof words);
		for (int j = 0; j < 4; j++)
			lane[j] = (lane[j] ^ words[j]) * UINT64_C(1099511628211);
		p += sizeof words;
		n -= sizeof words;
	}
	for (int j = 0; j < 4; j++)
		mix (lane[j]);
	while (n--)
		mix (*p++);
}

/* Canonicalize only process-dependent addresses, restoring the exact
 * pointers before the next call. Every other byte (including padding,
 * untouched 0xa5 bytes and buffer tails) contributes as-is. */
static void record_client (int k)
{
	client_t *cl = &svs.clients[k];
	FILE *download = cl->download;
	int datagram = cl->datagram.data == cl->datagram_buf;

	if (cl->edict != &edicts[k + 1] || cl->netchan.message.data != cl->netchan.message_buf)
	{
		fprintf (stderr, "MISMATCH client %d: edict or netchan pointer\n", k);
		exit (1);
	}
#ifdef NFILES
	if (download)
	{
		int i = 0;
		while (i < NFILES && download != (FILE *) &fake_files[i])
			i++;
		if (i == NFILES)
		{
			fprintf (stderr, "MISMATCH client %d: unknown download\n", k);
			exit (1);
		}
		mix (i + 1);
	}
	else
		mix (0);
	cl->download = NULL;
#endif
	mix (datagram);
	if (datagram)
		cl->datagram.data = NULL;
	cl->edict = NULL;
	cl->netchan.message.data = NULL;
	record (cl, sizeof *cl);
	cl->edict = &edicts[k + 1];
	cl->netchan.message.data = cl->netchan.message_buf;
	if (datagram)
		cl->datagram.data = cl->datagram_buf;
	cl->download = download;
}

static void finish_case (long i, const char *log, size_t len, int whole)
{
	mix (i);
	record (log, len);
	record (edicts, sizeof edicts);
	if (whole)
	{
		byte *data[2];
		const size_t start = offsetof (server_static_t, clients);
		const size_t end = start + sizeof svs.clients;
		for (int j = 0; j < 2; j++)
		{
			data[j] = svs.log[j].data;
			mix (data[j] == svs.log_buf[j]);
			if (data[j] == svs.log_buf[j])
				svs.log[j].data = NULL;
		}
		record (&svs, start);
		for (int j = 0; j < MAX_CLIENTS; j++)
			record_client (j);
		record ((const byte *) &svs + end, sizeof svs - end);
		for (int j = 0; j < 2; j++)
			svs.log[j].data = data[j];
	}
	if ((i + 1) % BATCH == 0)
	{
		printf ("batch %ld %016llx\n", i + 1, (unsigned long long) digest);
		fflush (stdout);
		digest = 0;
	}
}
