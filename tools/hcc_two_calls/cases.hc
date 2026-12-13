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
// Case header:  // case NAME: expect VALUE [fields N] [warns NAME] [ONLY]
//               // case NAME: expect think ENTITY VALUE [ONLY]
//               // case NAME: expect bytes HEX [ONLY]
//               // case NAME: expect error [ONLY]
// "think" checks the one thinktime the case runs instead of test()'s
// result, "bytes" the string test() returns.  "fields" pins the image's
// entity field count and "warns" requires a compiler warning naming NAME.
// "with -oi,-os" compiles the case with those options as well (dhcc
// ignores options it does not know).  ONLY is hcc-only or dhcc-only, for
// syntax just one of them has.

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

// Shared temporaries (GitHub #741).  hcc moves a temporary whose
// references run straight from its write to its last read, with no call
// or jump between, into a pool of globals every function shares, and
// keeps the rest where they were.  Each case keeps two or more of them
// live at once around something a careless pool would get wrong: a loop's
// back edge, a call that holds a value while the callee uses the same
// pool, a vector beside floats, a switch that falls through, recursion.
// The harness also compiles each case with -noot and checks that the two
// images move the same values.

// Temporaries of one iteration, a call among them, and the loop test.
// case share_loop: expect 90
float(float n) sloop =
{
	local float i, s;
	i = 0;
	s = 0;
	while (i < n)
	{
		s = s + (i + 1) * (i + 2) + inc(i) * (i + 3);
		i = i + 1;
	}
	return s;
};
float() test = { return sloop(4); };

// The loop test holds inc(i) across dbl(i) on every pass.
// case share_loop_cond_calls: expect 399
float() test =
{
	local float i, s;
	i = 0;
	s = 0;
	while (inc(i) + dbl(i) < 20)
	{
		s = s + (i * 2 + 1) * (inc(i) + 3);
		i = i + 1;
	}
	return s;
};

// The test is at the bottom, so the back edge jumps up into the body.
// case share_do_while: expect 38
float() test =
{
	local float i, s;
	i = 3;
	s = 0;
	do
	{
		s = s * 2 + (i + 1) * (i - 1);
		i = i - 1;
	} while (i * 2 + 1 >= 2);
	return s;
};

// "n * 3 + 1" is held across the recursive call, while the callee fills
// the pool with the same expression's temporaries.
// case share_held_recursion: expect 77
float(float n) shr =
{
	if (n < 1)
		return 1;
	return (n * 3 + 1) + shr(n - 1) * (n + 2) - (n * n + inc(n));
};
float() test = { return shr(3); };

// A vector and floats in one recursive function.
// case share_recursion_mix: expect 224
float(float n) srm =
{
	local vector v;
	if (n < 1)
		return 0;
	v = (n * '1 2 3') + ((n + 1) * '1 0 0');
	return v * '1 1 1' + srm(n - 1) * (n + 1) + v_y;
};
float() test = { return srm(3); };

// MUL_FV writes its result word by word while reading its float operand,
// so the result must not take the float's word even though the float is
// last read there.
// case share_vector_float: expect 1296
float(float x) svf = { return ((x + 1) * '2 3 4') * '1 10 100'; };
float() test = { return svf(2); };

// Vector and float temporaries freed and taken in turn.
// case share_vector_mix: expect 10631
float(float a, float b) svm =
{
	local vector v;
	v = (a * '1 0 0' + (b + 1) * '0 1 0') + ((a + b) * 2) * '0 0 1';
	return v_x + v_y * 10 + v_z * 100 + (v * '1 1 1') * 1000;
};
float() test = { return svm(1, 2); };

// Case 1 falls through into case 2.
// case share_switch: expect 231518 hcc-only
float(float k) ssw =
{
	local float r;
	r = 0;
	switch (k)
	{
	case 1:
		r = r + (k * 2 + 1) * (k + 4);
	case 2:
		r = r + inc(k) * (k + 3);
		break;
	case 3..5:
		r = (k + 1) * (k + 2) + dbl(k);
		break;
	default:
		r = 0 - (k + 1) * 2;
	}
	return r;
};
float() test = { return ssw(1) * 10000 + ssw(2) * 100 + ssw(4) + ssw(9); };

// A case label may be an expression.  Its code runs where the label
// stands, so only when case 0 falls into it, and the case table after the
// body reads the result, kept from the activation that last ran it, as
// Raven's hcc compiled it.  That temporary spans jumps, so it keeps a
// global of its own.
// case share_case_expr: expect 1110 hcc-only
float(float k, float base) sce =
{
	local float r;
	r = 0;
	switch (k)
	{
	case 0:
		r = 1;
	case base + 1:
		r = r + 10;
		break;
	default:
		r = 20;
	}
	return r;
};
float() test = { return sce(0, 2) * 100 + sce(3, 2); };

// The condition's temporaries end at the jump; each branch makes its own.
// case share_if_else: expect 12112
float(float x) sie =
{
	if ((x + 1) * 2 > (x * 3))
		return (x + 2) * (x + 3);
	else
		return (x - 1) * (x - 2) + 100;
};
float() test = { return sie(1) * 1000 + sie(5); };

// break and continue in a loop body without braces (#782, ported from
// jsHexen2-hcc c34d8a6).  hcc raised the break level only at a "{", so a
// break in an unbraced body took the level of the code around the loop.
// At function level nothing patched its GOTO, which jumped to itself
// until the runaway-loop error; inside a braced loop it left that loop
// instead.  dhcc has no break, continue or switch, so these are hcc-only.
// case loop_while_single_break: expect 4 hcc-only
float() test =
{
	local float x;
	x = 0;
	while (x < 10) if (x == 4) break; else x = x + 1;
	return x;
};

// case loop_while_single_continue: expect 8 hcc-only
float() test =
{
	local float x, y;
	x = 0;
	y = 0;
	while (x < 4) if ((x = x + 1) == 2) continue; else y = y + x;
	return y;
};

// The inner break left the outer loop, so x was never incremented.
// case loop_nested_single_break: expect 2 hcc-only
float() test =
{
	local float x;
	x = 0;
	while (x < 2) { while (1) break; x = x + 1; }
	return x;
};

// case loop_until_single_break: expect 5 hcc-only
float() test =
{
	local float x;
	x = 0;
	until (x >= 10) if (x == 5) break; else x = x + 1;
	return x;
};

// case loop_loop_single_break: expect 6 hcc-only
float() test =
{
	local float x;
	x = 0;
	loop if (x == 6) break; else x = x + 1;
	return x;
};

// case loop_do_while_single_break: expect 3 hcc-only
float() test =
{
	local float x;
	x = 0;
	do if (x == 3) break; else x = x + 1; while (x < 10);
	return x;
};

// case loop_do_until_single_continue: expect 8 hcc-only
float() test =
{
	local float x, y;
	x = 0;
	y = 0;
	do if ((x = x + 1) == 2) continue; else y = y + x; until (x >= 4);
	return y;
};

// A continue inside a switch goes to the loop around it, here a loop
// whose body is the switch.
// case loop_single_switch_continue: expect 4 hcc-only
float() test =
{
	local float x, y;
	x = 0;
	y = 0;
	while (x < 3) switch (x = x + 1) { case 2: continue; default: y = y + x; }
	return y;
};

// case switch_continue_no_loop: expect error hcc-only
float() test =
{
	switch (1) { case 1: continue; }
	return 0;
};

// The switch table follows the body, so a body that can fall off its end
// needs a GOTO past the table.  hcc left it out when the last statement
// was any GOTO, here the loop's back edge or the break of an "if", so
// sw(2) fell into the table, matched default again and looped.
// case switch_tail_while_break: expect 79 hcc-only
float(float k) sw =
{
	local float x;
	x = 9;
	switch (k) { case 1: x = 7; break; default: while (0) break; }
	return x;
};
float() test = { return sw(1) * 10 + sw(2); };

// case switch_tail_if_break: expect 79 hcc-only
float(float k) sw =
{
	local float x;
	x = 9;
	switch (k) { case 1: x = 7; break; default: if (k == 5) break; }
	return x;
};
float() test = { return sw(1) * 10 + sw(2); };

// A second default silently replaced the first; jsHexen2-hcc rejects it.
// case switch_duplicate_default: expect error hcc-only
float(float k) sw =
{
	local float x;
	x = 0;
	switch (k) { case 1: x = 1; break; default: x = 2; break; default: x = 3; }
	return x;
};
float() test = { return sw(5); };

// A default outside a switch body was accepted and ignored.
// case default_outside_switch: expect error hcc-only
float() test =
{
	local float x;
	x = 0;
	while (x < 1) { default: x = x + 1; }
	return x;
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

// Four older miscompiles (#742).
//
// A global string initialised in its declaration stored pr_immediate.string,
// which the lexer never sets for a string: the bits of the last number read
// (9 here, 0x41100000), an offset outside the string pool.
// case global_string_init: expect bytes 6162
float GF = 9;
string SC = "ab";
string() test = { return SC; };

// The same for each element of an initialised string array.
// case global_string_array: expect bytes 6364 hcc-only
float GF = 9;
string SA[2] = { "ab", "cd" };
string() test = { return SA[1]; };

// dhcc's "->" index takes no string array; the bare name is the first
// element.
// case global_string_array_dhcc: expect bytes 6162 dhcc-only
float GF = 9;
string SA[2] = { "ab", "cd" };
string() test = { return SA; };

// A builtin declared "= #1" with named parameters.  hcc took only ": 1",
// so it read on for a body and said "missing return".
// case builtin_hash: expect 7 fields 1
.float health;
entity(float n) num_ent = #1;
void(float n) unused_builtin = #2;
float() test =
{
	local entity e;
	e = num_ent(3);
	e.health = 7;
	return e.health;
};

// dhcc's alias names another def's storage.  It gave a field alias an
// entity field of its own (3 fields, not 2).
// case alias_field: expect 703 fields 2 dhcc-only
.float health, armor;
.float h alias armor;
entity ent;
float() test =
{
	ent.health = 3;
	ent.h = 7;
	return ent.armor * 100 + ent.health;
};

// A vector alias's components are the aliased vector's.  They were three
// globals of their own, past the end of the globals then in use.
// case alias_vector: expect 321 dhcc-only
vector gv;
vector av alias gv;
float() test = { gv = '1 2 3'; return av_x + av_y * 10 + av_z * 100; };

// The same for a .vector: no entity fields of its own.
// case alias_field_vector: expect 321 fields 3 dhcc-only
.vector org;
.vector o2 alias org;
entity ent;
float() test =
{
	ent.org = '1 2 3';
	return ent.o2_x + ent.o2_y * 10 + ent.o2_z * 100;
};

// A parameter or local named like a global of the same type is that
// global, as Raven's compiler had it: hw and siege's poly_HitEffect take
// "vector v_forward" and want the global.  So it stays, with a warning.
// A parameter gets its argument copied to the function's own slots, never
// read: f returns the global, 5, not 3.
// case global_parm_named: expect 5 warns health
float health;
float(float health) f = { return health; };
float() test = { health = 5; return f(3); };

// A local so named writes the global.
// case global_local_named: expect 12 warns stemp
float stemp;
float(float x) setg = { local float stemp; stemp = x; return 0; };
float() test = { stemp = 2; setg(12); return stemp; };

// A vector's components follow the vector: gv_x names the global's, as gv
// does.  (A .vector parameter so named is refused: field_parm_shadow_vector.)
// case global_parm_named_vector: expect 321 warns gv
vector gv;
float(vector gv) f = { return gv_x + gv_y * 10 + gv_z * 100; };
float() test = { gv = '1 2 3'; return f('7 8 9'); };

// The engine copies argument i to the i'th parameter slot from parm_start
// whatever the parameter is named.  A parameter that is the global took no
// slot, so the next parameter's slot got its argument: n read 3, not 7.
// jsHexen2-hcc refuses this shape when a field parameter follows (its
// e89afbc); hcc gives the global-named parameter its slot instead.
// case global_parm_shift: expect 7 warns health
float health;
float(float health, float n) f = { return n; };
float() test = { health = 5; return f(3, 7); };

// The same in front of a field parameter: fld read the float 1 as a field.
// case global_parm_shift_field: expect 7 fields 2 warns value
.float hp, armor;
float value;
entity ent;
float(float value, .float fld) pick = { return ent.fld; };
float() test = { ent.hp = 3; ent.armor = 7; return pick(1, armor); };

// After it, the argument used to be "bad parm order".
// case global_parm_second: expect 37 warns health
float health;
float(float n, float health) f = { return n * 10 + health; };
float() test = { health = 7; return f(3, 9); };

// With no slot, the argument's copy landed on the next global: here g, so
// calling g ran function number 3.0f.
// case global_parm_clobber: expect 4 warns health
float health;
float(float health) f = { return health; };
float() g = { return 4; };
float() test = { health = 5; f(3); return g(); };

// The same slot, when it is the function's only parameter: the argument
// went into the first word the function allocated, here the immediate
// 2, so f(99) returned 101 instead of 42 (audit of #775).
// case global_parm_only_immediate: expect 42 warns health
float health;
float(float health) f = { return 40 + 2; };
float() test = { return f(99); };

// A vector whose component name is taken got no word for that component,
// so it ran into the next definition, and a vector parameter moved every
// later parameter a word: f returned 33, not 713.  Refused.
// case vector_component_taken: expect error
float value_y;
float(vector value, float n) f = { return n * 100 + value_x * 10 + value_z; };
float() test = { return f('1 2 3', 7); };

// case vector_component_taken_field_parm: expect error
.float hp, armor;
float value_y;
entity ent;
float(vector value, .float fld) pick = { return ent.fld; };
float() test = { ent.hp = 3; ent.armor = 7; return pick('1 2 3', armor); };

// case vector_component_taken_local: expect error
float v_y;
float() test = { local vector v; local float k; k = 5; v = '1 2 3'; return k; };

// case vector_component_taken_global: expect error
float g_y;
vector g;
float() test = { return 0; };

// case vector_component_taken_field: expect error
.float org_y;
.vector org;
float() test = { return 0; };

// The third and later arguments are read when they are evaluated, left to
// right, even when a later argument's call changes the variable: c is x's
// 1 and d is v's '2 2 2', not change()'s 9s.  (The first two arguments are
// the call's own operands and are read at the call, as Raven's had it.)
// case parm_global_changed_later: expect 124
float x;
vector v;
float(float a, float b, float c, vector d, float e) take =
{
	return c * 100 + d_z * 10 + e;
};
float() change = { x = 9; v = '9 9 9'; return 4; };
float() test = { x = 1; v = '2 2 2'; return take(1, 2, x, v, change()); };

// The first two arguments are the OP_CALLn statement's own operands, so the
// engine reads them when the call runs, after every later argument: a later
// argument's call that changes the variable passed first or second gives
// the callee the new value.  Raven's HCC, dhcc and jsHexen2-hcc 1.0.3 all
// compile it this way, and hcc keeps it (GitHub #777): left to right would
// give 14 here and 114 below.  No call in our h2 or portals code passes a
// variable that a later argument can change.
// case parm12_global_changed_later: expect 94
float x;
float() change = { x = 9; return 4; };
float(float a, float b) pass2 = { return a * 10 + b; };
float() test = { x = 1; return pass2(x, change()); };

// case parm2_global_changed_later: expect 194
float x;
float() change = { x = 9; return 4; };
float(float a, float b, float c) pass3 = { return a * 100 + b * 10 + c; };
float() test = { x = 1; return pass3(1, x, change()); };

// An assignment inside an argument (#782; the first four cases are from
// jsHexen2-hcc aa31e2f).  The value of "x = g" is the value assigned, not
// whatever g holds when the call runs: hcc handed on g itself, so a later
// argument that wrote g changed the first argument too.  "g += 2" handed
// on g the same way.  Unlike a plain variable (above), the value is
// copied out when a later argument may write it.
// case asg_global_then_change: expect 1
float g = 1;
float() change = { g = 9; return 2; };
float(float a, float b) pick = { return a; };
float() test = { local float x; return pick(x = g, change()); };

// case asg_reassign_same_expr: expect 109
float g;
float() test = { local float x; g = 1; return two(x = g, g = 9); };

// case asg_addstore_same_expr: expect 309
float g;
float() test = { g = 1; return two(g += 2, g = 9); };

// A field read left its load as the last statement, so the assignment in
// the next argument turned it into a store through that field: this wrote
// 1 into ent.health and made x a pointer.
// case asg_field_read_then_assign: expect 301
.float health;
entity ent;
float() test = { local float x; ent.health = 3; return two(ent.health, x = inc(0)); };

// case asg_subassign_same_expr: expect 209
float g;
float() test = { g = 3; return two(g -= 1, g = 9); };

// case asg_mulassign_same_expr: expect 609
float g;
float() test = { g = 2; return two(g *= 3, g = 9); };

// case asg_divassign_same_expr: expect 409
float g;
float() test = { g = 8; return two(g /= 2, g = 9); };

// case asg_second_arg_then_change: expect 112
float g;
float() change = { g = 9; return 2; };
float() test = { local float x; g = 1; return three(1, x = g, change()); };

// The third and later arguments are stored as they are evaluated, so these
// were right already.
// case asg_third_arg_then_change: expect 1212
float g;
float() change = { g = 9; return 2; };
float() test = { local float x; g = 1; return four(1, 2, x = g, change()); };

// case asg_third_arg_after_field_read: expect 1313
.float health;
entity ent;
float() test =
{
	local float x;
	ent.health = 3;
	return three(1, ent.health, x = inc(0)) * 10 + ent.health;
};

// case asg_vector_then_change: expect 123
vector g = '1 2 3';
float() change = { g = '4 5 6'; return 2; };
float(vector a, float b) vpick = { return a_x * 100 + a_y * 10 + a_z; };
float() test = { local vector x; return vpick(x = g, change()); };

// case asg_vector_addstore_same_expr: expect 2349
vector g;
float(vector a, vector b) vtwo = { return (a_x * 100 + a_y * 10 + a_z) * 10 + b_x; };
float() test = { g = '1 2 3'; return vtwo(g += '1 1 1', g = '9 9 9'); };

// A store through a field hands on its source, here g.
// case asg_field_global_then_change: expect 1021
.float health;
entity ent;
float g;
float() change = { g = 9; return 2; };
float() test =
{
	local float r;
	g = 1;
	r = two(ent.health = g, change());
	return r * 10 + ent.health;
};

// case asg_field_literal_then_change: expect 5029
.float health;
entity ent;
float() change = { ent.health = 9; return 2; };
float() test =
{
	local float r;
	r = two(ent.health = 5, change());
	return r * 10 + ent.health;
};

// case asg_field_addstore_same_expr: expect 3099
.float health;
entity ent;
float() test =
{
	local float r;
	ent.health = 1;
	r = two(ent.health += 2, ent.health = 9);
	return r * 10 + ent.health;
};

// A field assignment nested in another one's right side: hcc refused it
// ("type mismatch for =") because the inner one changed the field type
// the outer one checked against.
// case asg_field_nested: expect 246
.float health;
.vector org;
entity ent;
float() test =
{
	ent.org = (ent.health = 2) * '1 2 3';
	return ent.org_x * 100 + ent.org_y * 10 + ent.org_z;
};

// case asg_nested_call: expect 202
float g;
float() change = { g = 9; return 2; };
float() test = { local float x; g = 1; return two(1, two(x = g, change())); };

// case asg_chain_then_change: expect 102
float g;
float() change = { g = 9; return 2; };
float() test = { local float x, y; g = 1; return two(x = y = g, change()); };

// The same holds for an operator's left operand.
// case asg_operand_then_change: expect 3
float g;
float() change = { g = 9; return 2; };
float() test = { local float x; g = 1; return (x = g) + change(); };

// case asg_operand_after_field_read: expect 4
.float health;
entity ent;
float() test = { local float x; ent.health = 3; return ent.health + (x = inc(0)); };

// And for the function called: the call statement reads it after the
// arguments.
// case asg_function_then_change: expect 1
float(float a) fb = { return 2; };
float(float a) fg = { return 1; };
float(float a) fv = { return 0; };
float() change = { fg = fb; return 0; };
float() test = { return (fv = fg)(change()); };

// RETURN and the OP_CALLn argument copies read three words whatever the
// type.  With nothing after it, a 1-word temporary at the end of the
// globals was read past the end (jsHexen2-hcc's a708f3b, under -noot);
// hcc's ReserveGlobalTail pads the block, and the interpreter refuses a
// read past it.
// case tail_call1: expect 3
float x;
void(float n) foo = { x = n; };
float() test = { foo(x + 1); x = 2; x = 3; return x; };

// case tail_call2: expect 1
float x;
void(float a, float b) foo = { x = b; };
float() test = { foo(x, x + 1); return x; };

// case tail_return: expect 7
float x;
float() test = { x = 6; return x + 1; };

// An alias of nothing, or of a name already declared, is refused.
// case alias_undeclared: expect error dhcc-only
.float h alias nosuch;
float() test = { return 0; };

// case alias_redeclared: expect error dhcc-only
.float health, armor;
.float armor alias health;
float() test = { return 0; };

// A string literal may reuse only an immediate's global, never a variable
// initialised with the same text: once initialised strings held their
// text, "ab" found the variable, so assigning it changed the literal.
// hcc's hash lookup found a variable whose name is the literal's text.
// case literal_named_like_text: expect bytes 6162
string ab = "ab";
string() test = { ab = "zz"; return "ab"; };

// case literal_named_like_text_os: expect bytes 6162 with -os
string ab = "ab";
string() test = { ab = "zz"; return "ab"; };

// hcc -oi, and dhcc always, search every initialised def for the value.
// case literal_after_string_init: expect bytes 6162 with -oi
string S = "ab";
string() test = { S = "zz"; return "ab"; };

// case literal_after_local_init: expect bytes 6162 with -oi
string() test = { local string s = "ab"; s = "zz"; return "ab"; };

// Floats and vectors still reuse named constants under -oi and in dhcc,
// as Raven's hcc did, and the -oi images depend on it, so a write to such
// a constant changes the literal too.  tools/hcc_oi_alias_check.py fails
// any shipped image with such a write (#746); this is the hazard it is for.
// case literal_after_float_init: expect 8 with -oi
float F = 7;
float() test = { F = 8; return 7; };

// A vector alias's alias_x must not take over a global of that name.
// case alias_component_redeclared: expect error dhcc-only
vector gv;
float av_x;
float() early = { av_x = 9; return 0; };
vector av alias gv;
float() test = { gv = '1 2 3'; early(); return av_x; };

// A body for an alias would replace the aliased function.
// case alias_function_body: expect error dhcc-only
float() f1 = { return 1; };
float() f2 alias f1;
float() f2 = { return 2; };
float() test = { return f1(); };

// A value for an alias would change the aliased constant.
// case alias_constant_value: expect error dhcc-only
float K = 3;
float c alias K;
float c = 5;
float() test = { return K; };

// Builtin 0 would be a function starting at statement 0.
// case builtin_zero: expect error
entity(float n) b0 = #0;
float() test = { return 0; };

// case builtin_zero_colon: expect error hcc-only
entity b0(float n) : 0;
float() test = { return 0; };
