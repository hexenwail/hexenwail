// Expressions whose operands come from two calls (GitHub #731).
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
