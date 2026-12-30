/* Frame-local presentation storage. cl_packed_hw.rs reads each packet
 * transactionally before publishing any of its projectiles. */
#define HWCL_MAX_PACKED_RAVENS 32
#define HWCL_MAX_PACKED_MISSILES 32

/* One-based precache slots, not model pointers: slot zero is NULL. */
typedef struct {
	int raven, ravenshot, ball, star;
} hwcl_packed_models_t;
extern hwcl_packed_models_t HWCL_IndexPackedModels (const char names[][64], int count);

typedef struct
{
	vec3_t origin;
	vec3_t angles;
	int frame;
	int model;
} hwcl_packed_raven_t;

typedef struct
{
	vec3_t origin;
	int type;
} hwcl_packed_missile_t;

enum
{
	HWCL_RAVEN_MODEL,
	HWCL_RAVEN2_MODEL
};

static hwcl_packed_raven_t hwcl_packed_ravens[HWCL_MAX_PACKED_RAVENS];
static hwcl_packed_missile_t hwcl_packed_missiles[HWCL_MAX_PACKED_MISSILES];
static int hwcl_num_packed_ravens;
static int hwcl_num_packed_missiles;

extern int HWCL_ReadPackedRavens (hwcl_packed_raven_t *pool, int used);
extern int HWCL_ReadPackedMissiles (hwcl_packed_missile_t *pool, int used);

static void HWCL_ParsePackedMissiles (void)
{
	hwcl_num_packed_missiles = HWCL_ReadPackedMissiles (hwcl_packed_missiles,
			hwcl_num_packed_missiles);
}

static void HWCL_ParseNails (void)
{
	hwcl_num_packed_ravens = HWCL_ReadPackedRavens (hwcl_packed_ravens,
			hwcl_num_packed_ravens);
}
