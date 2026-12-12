// Expressions whose operands come from two calls (GitHub #731), and
// recursive calls (GitHub #735).
//
// A call leaves its result in the single OFS_RETURN global, and random()
// writes it too.  A compiler that hands the first call's result to the
// operator, or to a later call as an argument, by naming OFS_RETURN
// reads whatever the second call left there.  Each case below returns a
// value that the miscompiled form gets wrong.
//
// tools/test_hcc_two_calls.py compiles everything above the first case
// together with one case at a time, runs test() in a small interpreter of
// the engine's opcodes, and compares the result with "expect".  That
// interpreter's random() always draws 0.25.
//
// Case header:  // case NAME: expect VALUE [hcc-only]
//               // case NAME: expect think ENTITY VALUE [hcc-only]
// "think" checks the one thinktime the case runs instead of test()'s
// result.  hcc-only cases use syntax dhcc does not have.

void end_sys_globals;
void end_sys_fields;

float(float x) dbl = { return x * 2; };
float(float x) inc = { return x + 1; };
vector(float x) vec = { return x * '1 2 3'; };
string(float x) str = { if (x) return "one"; return "zero"; };
float(float a, float b) two = { return a * 100 + b; };
float(float a, float b, float c) three = { return a * 100 + b * 10 + c; };
float(float a, float b, float c, float d) four =
{
	return a * 1000 + b * 100 + c * 10 + d;
};
float(float a, float b, float c, float d, float e) five =
{
	return a * 10000 + b * 1000 + c * 100 + d * 10 + e;
};
float(float a, float b, vector c, float d) vparm =
{
	return a * 1000 + b * 100 + c_x * 10 + c_z + d;
};
// Writes OFS_PARM0..3 from inside the callee, not from the call site.
float(float x) deep = { return four(9, 9, 9, x); };

// case add: expect 17
float() test = { return dbl(3) + inc(10); };

// case sub_order: expect 5
float() test = { return inc(10) - dbl(3); };

// case mul: expect 12
float() test = { return dbl(3) * inc(1); };

// case div: expect 6
float() test = { return dbl(6) / inc(1); };

// case gt: expect 1
float() test = { return dbl(3) > inc(3); };

// case lt_order: expect 1
float() test = { return inc(3) < dbl(3); };

// case eq: expect 0
float() test = { return dbl(1) == inc(2); };

// golem/mezzoman/yakman: visible(self.enemy) && infront(self.enemy)
// case and: expect 0
float() test = { return dbl(0) && inc(10); };

// case or: expect 1
float() test = { return inc(0) || dbl(0); };

// case bitor: expect 3
float() test = { return dbl(1) | inc(0); };

// PlayerTouch: normalize(a) * normalize(b) > 0.2
// case dot: expect 28
float() test = { return vec(1) * vec(2); };

// case vec_add: expect 963
float() test =
{
	local vector v;
	v = vec(1) + vec(2);
	return v_x + v_y * 10 + v_z * 100;
};

// The second call's type replaced the first's, so this picked the
// vector-by-vector opcode and failed to compile.
// case float_times_vec: expect 1284
float() test =
{
	local vector v;
	v = dbl(2) * vec(1);
	return v_x + v_y * 10 + v_z * 100;
};

// case vec_times_float: expect 1284
float() test =
{
	local vector v;
	v = vec(1) * dbl(2);
	return v_x + v_y * 10 + v_z * 100;
};

// case vec_eq: expect 0
float() test = { return vec(1) == vec(2); };

// case str_eq: expect 0
float() test = { return str(0) == str(1); };

// ai_pain: vectoyaw(...) + 90 * random(0.5, -0.5)
// case random_after: expect 10.25
float() test = { return dbl(5) + random(); };

// case random_before: expect 10.25
float() test = { return random() + dbl(5); };

// mezzoman/pentacles: infront(enemy_proj) && random() < 0.5
// case and_random: expect 0
float() test = { return dbl(0) && random() < 0.5; };

// case random_args: expect 3
float() test = { return random(inc(1), dbl(3)); };

// case randomv_after: expect 348.75 hcc-only
float() test =
{
	local vector v;
	v = vec(1) + randomv();
	return v_x + v_y * 10 + v_z * 100;
};

// case call_args: expect 611
float() test = { return two(dbl(3), inc(10)); };

// dthhorse/meteor: particle4(org, random(20), ..., random(10))
// case call_args_random: expect 110.5
float() test = { return three(1, random(), dbl(4)); };

// case call_args_late: expect 2537
float() test = { return four(dbl(1), 5, inc(2), 7); };

// A call in a later argument overwrites a third or later argument already
// stored in its parameter global.
// case parm_nested: expect 6908
float() test = { return four(1, 2, 3, four(5, 6, 7, 8)); };

// case parm_deep: expect 11224
float() test = { return four(1, 2, 3, deep(4)); };

// random() moves the first argument out of OFS_RETURN, then deep() moves
// the stored third and fourth arguments out of their parameter globals.
// case parm_after_copy: expect 35593.5
float() test = { return five(dbl(1), 5, 6, random(), deep(1)); };

// case parm_vector: expect 11204
float() test = { return vparm(1, 2, vec(1), deep(1)); };

// case nested: expect 20
float() test = { return dbl(dbl(3) + inc(3)); };

// case nested_mixed: expect 14
float() test = { return dbl(1) + inc(1) * dbl(3); };

// case grouped: expect 28
float() test = { return (dbl(1) + inc(1)) * (dbl(2) + inc(2)); };

// case three_calls: expect 14
float() test = { return dbl(3) + inc(1) + inc(5); };

// case thinktime: expect think 7 4 hcc-only
entity num_ent(float n) : 1;
float() test =
{
	thinktime num_ent(7) : dbl(2);
	return 0;
};

// One call per expression: these were always right and must stay so.
// case control_call_const: expect 7
float() test = { return dbl(3) + 1; };

// case control_const_call: expect 7
float() test = { return 1 + dbl(3); };

// case control_nested_single: expect 8
float() test = { return dbl(inc(3)); };

// case control_call_arg: expect 413
float() test = { return three(4, 1, inc(2)); };

// Recursion (GitHub #735).  A function's saved range, the globals
// EnterFunction pushes and LeaveFunction pops, ran only up to its last
// "local", so a parameter, or a temporary holding a value across a call,
// was left for a recursive call to overwrite.
// case fib: expect 55
float(float n) fib = { if (n < 2) return n; return fib(n - 1) + fib(n - 2); };
float() test = { return fib(10); };

// The third argument's temporary is held across the recursive call in the
// fourth.
// case sumargs: expect 2430
float(float n) sumargs =
{
	if (n < 1)
		return 0;
	return four(1, 2, n, sumargs(n - 1));
};
float() test = { return sumargs(2); };

// case same_call_recursive: expect 3
float(float n) rsame =
{
	if (n < 1)
		return 0;
	if (rsame(n - 1) == rsame(n - 1))
		return n;
	return -1;
};
float() test = { return rsame(3); };

// No temporary at all: the parameter itself is read after the call.
// case parm_after_recursion: expect 3
float(float n) down =
{
	if (n < 1)
		return 0;
	down(n - 1);
	return n;
};
float() test = { return down(3); };

// "step" is read only before the call, so only the loop carries it over.
// It follows "d", which a call between its references keeps saved anyway.
// case loop_parm_recursion: expect 12
float(float d, float step) walk =
{
	while (d < 10)
	{
		d = d + step;
		walk(100, 5);
	}
	return d;
};
float() test = { return walk(0, 4); };

// A vector temporary held across the recursive call.  The vector
// temporary of "vec(0) * 2" comes first and is not held, so the held one
// trades places with it.
// case vector_temp_recursion: expect 963
vector(float n) vrec =
{
	if (n < 1)
		return vec(0) * 2;
	return vec(n) + vrec(n - 1);
};
float() test =
{
	local vector v;
	v = vrec(2);
	return v_x + v_y * 10 + v_z * 100;
};

// case vector_parm_recursion: expect 9
float(vector v, float n) vp =
{
	if (n < 1)
		return 0;
	vp('0 0 0', n - 1);
	return v_x + n;
};
float() test = { return vp('7 0 0', 2); };

// An operand names only a vector's first word, so a vector parameter read
// whole after the call has to be held whole, not just its first word.  No
// later parameter stretches the saved range over it (#739 audit).
// case vec_parm_last: expect 2
float(float n, vector v) vlast =
{
	if (n < 1)
		return 0;
	vlast(n - 1, '0 0 0');
	return v * '0 1 0';
};
float() test = { return vlast(1, '1 2 3'); };

// case vec_parm_only: expect 3
vector(vector v) vonly =
{
	if (v_x < 1)
		return '0 0 0';
	vonly('0 0 0');
	return v;
};
float() test =
{
	local vector r;
	r = vonly('1 2 3');
	return r_z;
};

// Field-typed parameters and locals (#731).  jsHexen2-progs passes fields
// to functions, as in BackpackTake(.float fld, ...).  hcc compiled such a
// parameter as a parameter but also gave it an entity field of its own:
// one more slot on every entity and one more field name in the progs.  So
// these cases pin the image's entity field count as well as the result.
// case field_parm_read: expect 7 fields 2
.float health, armor;
entity ent;
float(entity e, .float fld) getf = { return e.fld; };
float() test =
{
	ent.health = 3;
	ent.armor = 7;
	return getf(ent, armor);
};

// e.fld = v compiles to OP_ADDRESS with the parameter as the field.
// case field_parm_write: expect 21 fields 2
.float health, armor;
entity ent;
void(entity e, .float fld, float v) addf = { e.fld = e.fld + v; };
float() test =
{
	ent.health = 1;
	ent.armor = 2;
	addf(ent, armor, 18);
	return ent.health + ent.armor;
};

// A field parameter handed on to another function's field parameter.
// case field_parm_pass: expect 73 fields 2
.float health, armor;
entity ent;
float(entity e, .float fld) getf = { return e.fld; };
float(entity e, .float f2) outer =
{
	return getf(e, f2) * 10 + getf(e, health);
};
float() test =
{
	ent.health = 3;
	ent.armor = 7;
	return outer(ent, armor);
};

// hcc also gave a .vector parameter the fields vf_x, vf_y and vf_z.
// case field_parm_vector: expect 654 fields 6
.vector org, vel;
entity ent;
float(entity e, .vector vf) vsum =
{
	local vector v;
	v = e.vf;
	e.vf = '4 5 6';
	return v_x + v_y * 10 + v_z * 100;
};
float() test =
{
	local vector v;
	ent.org = '1 2 3';
	ent.vel = '7 8 9';
	vsum(ent, org);
	v = ent.org;
	return v_x + v_y * 10 + v_z * 100;
};

// A field parameter named like a field is the parameter.  hcc took it
// for the field itself: e.health read health, not the field passed in,
// and the argument landed in the next parameter's global.
// case field_parm_shadow: expect 7303 fields 2
.float health, armor;
entity ent;
float(entity e, .float health, float n) pick =
{
	return e.health * 1000 + n;
};
float() test =
{
	ent.health = 3;
	ent.armor = 7;
	return pick(ent, armor, 300) + ent.health;
};

// The same as the first parameter, where hcc raised no "bad parm order"
// and compiled it silently wrong.
// case field_parm_shadow_first: expect 73 fields 2
.float health, armor;
entity ent;
float(.float health, entity e) pick = { return e.health; };
float() test =
{
	ent.health = 3;
	ent.armor = 7;
	return pick(armor, ent) * 10 + ent.health;
};

// A .vector parameter named like a .vector field could hide the name but
// not origin_x, which would still read the global field: refused.
// case field_parm_shadow_vector: expect error
.vector origin, vel;
entity ent;
float(entity e, .vector origin) f = { return e.origin_x; };
float() test =
{
	ent.origin = '5 5 5';
	ent.vel = '1 2 3';
	return f(ent, vel);
};

// The same for a field local.
// case field_local_shadow_vector: expect error
.vector origin;
float() test = { local .vector origin; return 0; };

// A .vector parameter with no such global is fine: e.vf reads and writes
// the whole vector.  (e.vf_x is "unknown value vf_x", as upstream has it.)
// case field_parm_vector_named: expect 3 fields 6
.vector origin, vel;
entity ent;
float(entity e, .vector origin2) f = { local vector v; v = e.origin2; return v_z; };
float() test =
{
	ent.origin = '5 5 5';
	ent.vel = '1 2 3';
	return f(ent, vel);
};

// The parameter survives a recursive call that passes another field.
// case field_parm_recursion: expect 77 fields 2
.float health, armor;
entity ent;
float(entity e, .float fld, float n) rf =
{
	if (n < 1)
		return e.fld;
	rf(e, health, n - 1);
	return e.fld * 10 + e.fld;
};
float() test =
{
	ent.health = 3;
	ent.armor = 7;
	return rf(ent, armor, 2);
};

// A field-typed local.  hcc refused it: "fields and functions must be
// global".
// case field_local: expect 79 fields 2
.float health, armor;
entity ent;
float() test =
{
	local .float f;
	f = armor;
	ent.f = 7;
	f = health;
	ent.health = 9;
	ent.f = ent.f + 70;
	return ent.health;
};

// An array of field locals would need entity fields: still refused.
// case field_local_array: expect error
.float health;
float() test = { local .float fa[2]; return 0; };

// A function returning a field.
// case field_return: expect 37 fields 2 hcc-only
.float health, armor;
entity ent;
.float pickfld(float n) { if (n) return armor; return health; }
float() test =
{
	ent.health = 3;
	ent.armor = 7;
	return ent.(pickfld(0)) * 10 + ent.(pickfld(1));
};

// Upstream's BackpackTake shape: a C-style definition with a field
// parameter among others.
// case field_parm_cstyle: expect 7 fields 2 hcc-only
.float health, armor;
entity ent;
float getf2(entity e, .float fld, float scale) { return e.fld * scale; }
float() test =
{
	ent.armor = 7;
	return getf2(ent, armor, 1);
};

// String escapes (#731).  jsHexen2-hcc reads \n, \" and \\, and a doubled
// backslash is one backslash in the string, which the engine's message
// code reads as a lettering escape ("\\1").  Any other escape is an error
// there and here.
// case esc_backslash: expect bytes 615c62
string() test = { return "a\\b"; };

// case esc_lettering: expect bytes 405c3120
string() test = { return "@\\1 "; };

// A backslash as the string's last character.
// case esc_trailing: expect bytes 5c
string() test = { return "\\"; };

// case esc_backslash_quote: expect bytes 5c22
string() test = { return "\\\""; };

// A backslash and an n, not a newline.
// case esc_backslash_n: expect bytes 5c6e
string() test = { return "\\n"; };

// case esc_control_newline: expect bytes 610a62
string() test = { return "a\nb"; };

// case esc_unknown: expect error
string() test = { return "\1"; };
