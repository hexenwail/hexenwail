#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Mutate level initialization in a private engine archive and replay
# all three configurations against the frozen records.
#
#   bash engine/rust/sv_main/tests/spawn_mutants.sh            # every mutant
#   bash engine/rust/sv_main/tests/spawn_mutants.sh 'name re'  # matching ones
#
# A mutant that does not compile, or whose substitution changes nothing, is
# an error (exit 2), not a kill.  The mutants listed as EQUIVALENT are
# expected to survive; each has its proof at the site it mutates, and the run
# fails if one of them is killed (the proof is then wrong) or if anything
# else survives. Run it when sv_main_spawn.rs or the replay changes. Needs perl,
# cargo, cc -- run inside `nix develop`.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
root=$(cd "$here/../.." && pwd)
work=$(mktemp -d "${WORKDIR:-${TMPDIR:-/tmp}}/map-mutants.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
crate=$work/engine/rust
mkdir -p "$crate"
cp -r "$root"/{Cargo.toml,build.rs,src} "$crate/"
ln -s "$root"/{mathlib,hashindex} "$crate/"
ln -s "$root"/../hexenworld "$work/engine/"
export MAP_MUTATION=1 CARGO_INCREMENTAL=1
src="$crate/src/sv_main_spawn.rs"
shared="$crate/src/sv_spawn_edicts.rs"
precache="$crate/src/sv_spawn_precache.rs"
map="$crate/src/sv_spawn_map.rs"
sources=("$src" "$shared" "$precache" "$map")
for file in "${sources[@]}"; do cp "$file" "$work/${file##*/}.orig"; done
filter="${1:-}"

kill_cmd() {
	local out
	if ! out=$(cargo build --release --offline --manifest-path "$crate/Cargo.toml" \
		--target-dir "$work/target" --features sv_main_spawn 2>&1); then
		echo "BROKEN MUTANT (does not compile)" >&2
		echo "$out" | grep -E '^(error|warning: unused)' -A5 >&2 || true
		return 2
	fi
	printf '%s\n' "$out" >"$work/cargo.log"
	# a build that left the port out would be "killed" by a link error
	# (captured, not piped into grep -q: pipefail and SIGPIPE)
	local syms
	syms=$(nm "$work/target/release/libengine_rs.a" 2>/dev/null || true)
	if ! grep -q ' T SV_SpawnServer$' <<<"$syms"; then
		echo "BROKEN BUILD: the archive has no SV_SpawnServer" >&2
		cat "$work/cargo.log" >&2
		return 2
	fi
	local rc=0
	RUST_LIB="$work/target/release/libengine_rs.a" OUT="$work/h" \
		HARNESS_REUSE_OBJECTS=1 HARNESS_SPAWN="${MUTANT_SPAWN:-1500}" \
		bash "$here/../map/tests/replay.sh" spawn >"$work/last.log" 2>&1 || rc=$?
	if ((rc)) && ! grep -Eq '^MISMATCH|^test threshold_partition .*FAILED' "$work/last.log"; then
		tail -16 "$work/last.log" >&2
		return 2
	fi
	return "$rc"
}

# name|perl substitution. "shared: " selects sv_spawn_edicts.rs and
# "precache: " and "map: " select the corresponding sv_spawn_*.rs files.
# shellcheck disable=SC2016  # perl code, not shell
mutants=(
	# SV_SpawnServer: the prologue
	'hostname test inverted|s~\Q*hostname.string == 0\E~*hostname.string != 0~'
	'hostname default text|s~\Qc"UNNAMED"\E~c"UNNAMEd"~'
	'centertime arm on the wrong build|s~\Qif !f.loading.is_null() {\E(?=[^{}]*\Qunsafe { *(*f.loading).center_time_off\E)~if f.loading.is_null() {~'
	'centertime reset to 1|s~\Q*(*f.loading).center_time_off = 0.0;\E~*(*f.loading).center_time_off = 1.0;~'
	'devel line names another function|s~\Qc"SV_SpawnServer".as_ptr()\E~c"SV_SpawnServe".as_ptr()~'
	'physics walk reset to 1|s~\Qsv_physics_walk = 0;\E~sv_physics_walk = 1;~'
	'changelevel_issued test inverted|s~\Qsvs.changelevel_issued } != 0 {\E~svs.changelevel_issued } == 0 {~'
	'SaveGamestate(false)|s~\Qsave_level(1)?;\E~save_level(0)?;~'
	'reconnect test inverted|s~\Qif unsafe { sv.active } != 0 {\E~if unsafe { sv.active } == 0 {~'
	'flush_textures on the wrong build|s~\Qif !f.flush_textures.is_null() {\E~if f.flush_textures.is_null() {~'
	'flush_textures compares 63 chars|s~\Q(&raw mut sv.name).cast::<c_char>(), 64)\E~(&raw mut sv.name).cast::<c_char>(), 63)~'
	'flush_textures inverted|s~\Q, 64) != 0) as c_int\E~, 64) == 0) as c_int~'
	'map: coop test inverted (deathmatch)|s~\Qif unsafe { coop.integer } != 0 {\E~if unsafe { coop.integer } == 0 {~'
	'map: deathmatch forced to 1|s~\Qc"deathmatch".as_ptr(), c"0".as_ptr()\E~c"deathmatch".as_ptr(), c"1".as_ptr()~'
	'map: EQUIVALENT skill floor test < 1|s~\Qif *current_skill < 0 {\E~if *current_skill < 1 {~'
	'map: skill floor test < -1|s~\Qif *current_skill < 0 {\E~if *current_skill < -1 {~'
	'map: skill floor stores 1|s~\Q*current_skill = 0;\E~*current_skill = 1;~'
	'skill ceiling 5|s~\Qmap::latch_skill(&raw mut server::current_skill, 4)\E~map::latch_skill(&raw mut server::current_skill, 5)~'
	'map: skill set unclamped|s~\QCvar_SetValue(c"skill".as_ptr(), *current_skill as c_float);\E~Cvar_SetValue(c"skill".as_ptr(), skill.integer as c_float);~'
	'Host_ClearMemory dropped|s~\Qunsafe { clear_memory()?; }\E~~'
	'map: startspot copied when NULL|s~\Qif !startspot.is_null() {\E~if true {~'
	'map: startspot never copied|s~\Qif !startspot.is_null() {\E~if false {~'
	'map_checks or developer -> and|s~\Qmap_checks.integer != 0 || developer.integer != 0\E~map_checks.integer != 0 && developer.integer != 0~'
	'mapchecks.active not set|s~\Qsv.map.mapchecks.active = 1;\E~sv.map.mapchecks.active = 0;~'
	'loading total 99|s~\Q*(*f.loading).total = 100;\E~*(*f.loading).total = 99;~'
	'loading start 1|s~\Q*(*f.loading).current = 0;\E~*(*f.loading).current = 1;~'
	'loading stage 2|s~\Q*(*f.loading).stage = 1;\E~*(*f.loading).stage = 2;~'
	'first ShowLoadingSize dropped|s~\Q*(*f.loading).stage = 1;\E\n(\s*)\Qcrate::vm_callback::invoke((*f.loading).show)?;\E~*(*f.loading).stage = 1;~'
	'loading arm on the wrong build|s~\Qif !f.loading.is_null() {\E(?=[^{}]*\Qunsafe {\E\s*\Q*(*f.loading).total = 100;\E)~if f.loading.is_null() {~'
	'PR_LoadProgs dropped|s~\Qunsafe { crate::vm_callback::invoke(PR_LoadProgs)?; }\E~~'
	# the protocol sniff
	'userset test inverted|s~\Qif unsafe { sv_protocol_userset } == 0 {\E~if unsafe { sv_protocol_userset } != 0 {~'
	'builtin range from 106|s~\Q&& bi >= 107 &&\E~\&\& bi >= 106 \&\&~'
	'builtin range from 108|s~\Q&& bi >= 107 &&\E~\&\& bi >= 108 \&\&~'
	'builtin range to 113|s~\Q&& bi <= 112 {\E~\&\& bi <= 113 {~'
	'builtin range to 111|s~\Q&& bi <= 112 {\E~\&\& bi <= 111 {~'
	'EQUIVALENT builtin sign test dropped|s~\Qfirst_statement < 0 && bi\E~true \&\& bi~'
	'EQUIVALENT sniff loop does not break|s~\Qneeds_114 = true;\E\n(\s*)\Qbreak;\E~needs_114 = true;~'
	'sniff skips function 0|s~\Q(0..(*progs).functions)\E~(1..(*progs).functions)~'
	'sniff reads first_statement of the next function|s~\Qpr_functions.add(fi as usize)\E~pr_functions.add(fi as usize + 1)~'
	'114 upgrade picks protocol 100|s~\Qsv_protocol = PROTOCOL_UH2_114;\E~sv_protocol = PROTOCOL_HEXENWAIL_1;~'
	'114 line loses its em dash|s~\Qbuiltins \xe2\x80\x94 auto\E~builtins - auto~'
	'alpha field name|s~\QPR_HasField(c"alpha"\E~PR_HasField(c"Alpha"~'
	'alpha test inverted|s~\QPR_HasField(c"alpha".as_ptr()) != 0\E~PR_HasField(c"alpha".as_ptr()) == 0~'
	'alpha upgrade picks protocol 21|s~\Qsv_protocol = PROTOCOL_HEXENWAIL_1;\E~sv_protocol = PROTOCOL_UH2_114;~'
	'alpha line loses its em dash|s~\Q.alpha \xe2\x80\x94 auto\E~.alpha -- auto~'
	'loading +10 is 11|s~\Qloading_step(10)?;\E~loading_step(11)?;~'
	'loading +5 after strings is 6|s~\Qcrate::vm_callback::invoke(Host_LoadStrings)?;\E\n(\s*)\Qloading_step(5)?;\E~crate::vm_callback::invoke(Host_LoadStrings)?;\n${1}loading_step(6)?;~'
	'loading step on the wrong build|s~\Qif !f.loading.is_null() {\E(?=[^{}]*\Qunsafe {\E\s*\Qlet p = (*f.loading).current;\E)~if f.loading.is_null() {~'
	'Host_LoadStrings dropped|s~\Q    crate::vm_callback::invoke(Host_LoadStrings)?;\E~~'
	# the allocations
	'states for one client too many|s~\Q(maxclients() as usize).wrapping_mul(core::mem::size_of::<ClientState2>())\E~(maxclients() as usize + 1).wrapping_mul(core::mem::size_of::<ClientState2>())~'
	'max_edicts truncation saturates|s~\Qlet mut limit = cvt_c(value);\E~let mut limit = value as c_int;~'
	'max_edicts floor +1|s~\Qlimit = MIN_EDICTS;\E~limit = MIN_EDICTS + 1;~'
	'max_edicts floor test <=|s~\Qif limit < MIN_EDICTS {\E~if limit < MIN_EDICTS - 1 {~'
	'max_edicts ceiling -1|s~\Qlimit = MAX_EDICTS;\E~limit = MAX_EDICTS - 1;~'
	'max_edicts ceiling test|s~\Qif limit > MAX_EDICTS {\E~if limit > MAX_EDICTS + 1 {~'
	'shared: edicts allocation one edict short|s~\Qlimit.wrapping_mul(pr_edict_size)\E~(limit - 1).wrapping_mul(pr_edict_size)~'
	'datagram one byte short|s~\Qarray_len(&raw const sv.map.datagram_buf) as c_int,\E~array_len(&raw const sv.map.datagram_buf) as c_int - 1,~'
	'datagram name|s~\Qc"sv.datagram".as_ptr()\E~c"sv.datagrm".as_ptr()~'
	'reliable datagram on the datagram buffer|s~\Q(&raw mut sv.map.reliable_datagram_buf).cast(),\E~(&raw mut sv.map.datagram_buf).cast(),~'
	'reliable datagram name|s~\Qc"sv.reliable_datagram".as_ptr()\E~c"sv.reliable".as_ptr()~'
	'signon count left at 1|s~\Qsv.map.num_signon_buffers = 0;\E~sv.map.num_signon_buffers = 1;~'
	'signon buffer size -1|s~\Q(&raw mut sv.map.signon_bufs).cast(), SIGNON_SIZE as c_int)\E~(&raw mut sv.map.signon_bufs).cast(), SIGNON_SIZE as c_int - 1)~'
	'signon name|s~\Qc"sv.signon".as_ptr()\E~c"sv.signo".as_ptr()~'
	# the client and temp edicts
	'shared: num_edicts one more|s~\Q.wrapping_add(1).wrapping_add(temp_edicts)\E~.wrapping_add(2).wrapping_add(temp_edicts)~'
	'shared: client edicts start at 2|s~\QEDICT_NUM(i + 1)\E~EDICT_NUM(i + 2)~'
	'send_all_v not set|s~\Q(*cl).send_all_v = 1\E~(*cl).send_all_v = 0~'
	'shared: client loop one short|s~\Qwhile i < maxclients() {\E~while i + 1 < maxclients() {~'
	'temp edicts start one early|s~\QEDICT_NUM(i.wrapping_add(maxclients()).wrapping_add(1))\E~EDICT_NUM(i.wrapping_add(maxclients()))~'
	'ED_ClearEdict dropped|s~\QED_ClearEdict(ent);\E~~'
	'temp edict not freed|s~\Q(*ent).free = 1;\E~(*ent).free = 0;~'
	'freetime -998|s~\Q= -999.0;\E~= -998.0;~'
	'temp loop runs one long|s~\Qwhile i < unsafe { max_temp_edicts.integer }\E~while i <= unsafe { max_temp_edicts.integer }~'
	'state set active while loading|s~\Qsv.map.state = SS_LOADING;\E~sv.map.state = SS_ACTIVE;~'
	'paused left set|s~\Qsv.paused = 0;\E~sv.paused = 1;~'
	'map: time 2.0|s~\Q*time = 1.0;\E~*time = 2.0;~'
	'map: second name copy dropped|s~\Qq_strlcpy(self.name, self.server, self.name_size);\E(?=\s*q_snprintf\()~~'
	'map: model name format|s~\Qc"maps/%s.bsp".as_ptr()\E~c"maps/%s.bs".as_ptr()~'
	'world loaded with crash true|s~\QMod_ForName((&raw mut sv.map.modelname).cast::<c_char>(), 0)\E~Mod_ForName((&raw mut sv.map.modelname).cast::<c_char>(), 1)~'
	# the failure path
	'failure leaves sv active|s~\Qsv.active = 0;\E~sv.active = 1;~'
	'failure does not reset the loading counters|s~\Q            loading_done();\E\n~\n~'
	'failure does not end the plaque|s~\Q    crate::vm_callback::invoke((*f.loading).end)?;\E~~'
	'failure arm on the wrong build|s~\Qif !f.loading.is_null() {\E(?=[^{}]*\Qunsafe {\E\s*\Qloading_done();\E\s*\Qcrate::vm_callback::invoke\E)~if f.loading.is_null() {~'
	'failure carries on|s~\Q        return Ok(());\E(?=\n    \}\n[^\n]*\n    let models)~~'
	'failure line text|s~\QCouldn'"'"'t spawn server %s\E~Could not spawn server %s~'
	# the world and the precache lists
	'world into models[2]|s~\Q*models.add(1) = worldmodel();\E~*models.add(2) = worldmodel();~'
	'sky parse dropped|s~\Q    SV_ParseWorldspawnSky();\E~~'
	'mod_name not copied|s~\Q(&raw const fs_gamedir_nopath).cast(),\E~c"".as_ptr(),~'
	'SV_ClearWorld dropped|s~\Qunsafe { SV_ClearWorld(); }\E~~'
	'precache: sound precache 0 is the model name|s~\Q*sounds = dummy;\E~*sounds = world_name;~'
	'precache: model precache 0 is a fresh zero buffer|s~\Q*names = dummy;\E~*names = dummy.add(1);~'
	'model precache 1 is the map name|s~(\Q(&raw mut PRECACHE_DUMMY).cast(),\E\s*)\Q(&raw mut sv.map.modelname).cast::<c_char>()\E~${1}(&raw mut sv.name).cast::<c_char>()~'
	'precache: submodels start at 2|s~\Qlet mut i: c_int = 1;\E~let mut i: c_int = 2;~'
	'precache: submodels run one long|s~\Qwhile i < count() {\E~while i <= count() {~'
	'precache: submodel slot index check dropped|s~\Qassert!(slot < max_models);\E~~'
	'precache: submodel precache name is the next one|s~\Qlocal_name(i)\E~local_name(i + 1)~'
	'precache: submodel loaded with crash true|s~\Q*models.add(slot) = Mod_ForName(name, 0);\E~*models.add(slot) = Mod_ForName(name, 1);~'
	# the extended inventory
	'num_ex_items starts at 1|s~\Qsv.map.num_ex_items = 0;\E~sv.map.num_ex_items = 1;~'
	'ex_items always reallocated|s~\Qif unsafe { sv.map.ex_items.is_null() } {\E~if true {~'
	'ex_items allocation one item short|s~\QMAX_ITEMS.wrapping_mul(core::mem::size_of::<Item>())\E~(MAX_ITEMS - 1).wrapping_mul(core::mem::size_of::<Item>())~'
	'14 artifact icons|s~\Qin default_artifacts() {\E~in default_artifacts().take(14) {~'
	'artifact ids from 0|s~\Q(*item).id = id;\E~(*item).id = i;~'
	'artifact icon format|s~\Qc"gfx/arti%02d.lmp".as_ptr(), i)\E~c"gfx/arti%d.lmp".as_ptr(), i)~'
	'artifact icon from the next index|s~\Qc"gfx/arti%02d.lmp".as_ptr(), i)\E~c"gfx/arti%02d.lmp".as_ptr(), i + 1)~'
	'artifact icon truncated at 8|s~\QMAX_QPATH,\E~8,~'
	'num_ex_items not counted|s~\Qsv.map.num_ex_items += 1;\E~~'
	'pages always reallocated|s~\Qif unsafe { sv.map.ex_inventory_pages.is_null() } {\E~if true {~'
	'pages one per client short|s~\Qmaxclients().wrapping_mul(INVENTORY_PAGES)\E~maxclients().wrapping_mul(INVENTORY_PAGES - 1)~'
	'inactive clients re-pointed|s~\Qif (*client(i)).active != 0 {\E\n(\s*)\Q(*client(i)).ex_inventory\E~if (*client(i)).active == 0 {\n${1}(*client(i)).ex_inventory~'
	'every client gets page 0|s~\QSV_ClientInventoryPage(i);\E~SV_ClientInventoryPage(0);~'
	# the world entity and the progs globals
	'world entity cleared three bytes per field|s~\Q.wrapping_mul(4) as usize,\E~.wrapping_mul(3) as usize,~'
	'shared: world entity left free|s~\Q*free = 0 }\E~*free = 1 }~'
	'world model string is the map name|s~\Qworldmodel().cast::<c_char>()\E~(&raw mut sv.name).cast::<c_char>()~'
	'world model string uses server storage|s~\Qworldmodel().cast::<c_char>()\E~(&raw mut sv.map.modelname).cast::<c_char>()~'
	'shared: world modelindex 2|s~\Qmodelindex = 1.0;\E~modelindex = 2.0;~'
	'shared: solid is movetype_push|s~\Q*solid = SOLID_BSP;\E~*solid = qc::PUSH;~'
	'shared: movetype is solid_bsp|s~\Q*movetype = qc::PUSH;\E~*movetype = SOLID_BSP;~'
	'coop global gets deathmatch|s~\Q*sv_globals.coop = coop.value;\E~*sv_globals.coop = deathmatch.value;~'
	'globals branch inverted|s~\Q    if coop.integer != 0 {\E\n(\s*)\Q*sv_globals\E~    if coop.integer == 0 {\n${1}*sv_globals~'
	'deathmatch global gets coop|s~\Q= deathmatch.value;\E~= coop.value;~'
	'randomclass written when absent|s~\Qif !sv_globals.randomclass.is_null() {\E~if true {~'
	'randomclass never written|s~\Qif !sv_globals.randomclass.is_null() {\E~if false {~'
	'mapname is the startspot|s~\QPR_SetEngineString((&raw mut sv.name).cast::<c_char>());\E~PR_SetEngineString((&raw mut sv.map.startspot).cast::<c_char>());~'
	'startspot is the mapname|s~\QPR_SetEngineString((&raw mut sv.map.startspot).cast::<c_char>());\E~PR_SetEngineString((&raw mut sv.name).cast::<c_char>());~'
	'serverflags off by one|s~\Q= svs.serverflags as c_float;\E~= (svs.serverflags + 1) as c_float;~'
	'loading +5 before the entities is 4|s~\Qloading_step(5)?;\E(?=\s*\Qedicts::spawn_and_settle\E)~loading_step(4)?;~'
	'entities from the map name|s~\Qbrush::entities(worldmodel()),\E~(&raw mut sv.name).cast::<c_char>(),~'
	# activation, settle frames, baselines, serverinfo
	'not marked active|s~\Q|| sv.active = 1,\E~|| sv.active = 0,~'
	'left loading|s~\Q        SS_ACTIVE,\E~        SS_LOADING,~'
	'settle frametime 0.2|s~\Q        0.1,\E~        0.2,~'
	'shared: one settle frame|s~\Qfor _ in 0..2 {\E~for _ in 0..1 {~'
	'SV_CreateBaseline dropped|s~\Qlet error = unsafe { SvMain_TryCreateBaseline() };\E~let error = core::ptr::null::<c_char>();~'
	'signon total counts one buffer too many|s~\Qwhile i < sv.map.num_signon_buffers {\E~while i <= sv.map.num_signon_buffers {~'
	'signon total without the open buffer|s~\Qtotal = total.wrapping_add(sv.map.signon.cursize);\E~~'
	'signon buffers in use not +1|s~\Q(sv.map.num_signon_buffers).wrapping_add(1)\E~sv.map.num_signon_buffers~'
	'signon line names the buffer size|s~\Q        SIGNON_BUFFERS as c_int,\E~        SIGNON_SIZE as c_int,~'
	'serverinfo to inactive clients|s~\Qif (*host_client).active != 0 {\E~if (*host_client).active == 0 {~'
	'host_client not advanced|s~\Qhost_client = host_client.add(1);\E~~'
	'host_client starts at client 1|s~\Qhost_client = svs.clients;\E~host_client = svs.clients.add(1);~'
	'changelevel_issued left set|s~\Qsvs.changelevel_issued = 0;\E~svs.changelevel_issued = 1;~'
	'spawned line|s~\Qc"Server spawned.\n"\E~c"Server spawned\n"~'
	'checklist test inverted|s~\Qif unsafe { sv.map.mapchecks.active != 0 } {\E~if unsafe { sv.map.mapchecks.active == 0 } {~'
	'final loading reset dropped|s~\Qunsafe { loading_done(); }\E~~'
	# the checklist
	'header uses the full model path|s~\QCOM_SkipPath((&raw mut sv.map.modelname).cast::<c_char>())\E~(&raw mut sv.map.modelname).cast::<c_char>()~'
	'header flag normal|s~\Qlet safe = PRINT_SAFE;\E~let safe = PRINT_NORMAL;~'
	'warning for every result|s~\Qif matches!(status, MapCheck::Failed | MapCheck::Partial) {\E~if true {~'
	'ok mark missing|s~\QMapCheck::Ok => b'\''x'\'',\E~MapCheck::Ok => b'\''-'\'',~'
	'lightdata test inverted|s~\Qbrush::lightdata(worldmodel()).is_null()\E~brush::lightdata(worldmodel()).is_null() == false~'
	'visdata test inverted|s~\Qif unsafe { brush::visdata(worldmodel()).is_null() }\E~if unsafe { !brush::visdata(worldmodel()).is_null() }~'
	'pointfile name|s~\Qc"maps/%s.pts".as_ptr()\E~c"maps/%s.pt".as_ptr()~'
	'pointfile from the model name|s~\Qc"maps/%s.pts".as_ptr(),\E\n(\s*)\Q(&raw mut sv.name).cast::<c_char>(),\E~c"maps/%s.pts".as_ptr(),\n${1}(&raw mut sv.map.modelname).cast::<c_char>(),~'
	'pts test inverted|s~\QFS_FileExists(pointfile.as_ptr(), core::ptr::null_mut()) != 0\E~FS_FileExists(pointfile.as_ptr(), core::ptr::null_mut()) == 0~'
	'pointfile buffer one byte short|s~\QMAX_QPATH + b"maps/.pts".len()\E~MAX_QPATH + b"maps/.pts".len() - 1~'
	'no changelevel test 1|s~\Qif triggers == 0 {\E~if triggers == 1 {~'
	'single changelevel test 2|s~\Q} else if triggers == 1 {\E~} else if triggers == 2 {~'
	'single changelevel valid test inverted|s~\Q        if valid == triggers {\E~        if valid != triggers {~'
	'changespot test inverted|s~\Qif unsafe { *spot } != 0 {\E~if unsafe { *spot } == 0 {~'
	'changespot line shows the level twice|s~\Qlevel,\E\n(\s*)\Qspot,\E~level,\n${1}level,~'
	'many changelevels valid test inverted|s~\Q} else if valid == triggers {\E~} else if valid != triggers {~'
	'missing count reversed|s~\Qtriggers.wrapping_sub(valid)\E~valid.wrapping_sub(triggers)~'
	'intermission test inverted|s~\Qif intermission != 0 {\E~if intermission == 0 {~'
	'intermission dm test >= 0|s~\Q} else if dm_spawns > 0 {\E~} else if dm_spawns >= 0 {~'
	'intermission counts as a warning|s~\QMapCheck::NotApplicable,\E\n(\s*)\Qc"info_intermission (none\E~MapCheck::Partial,\n${1}c"info_intermission (none~'
	'skill triggers > 1|s~\Qtriggers > 0\E~triggers > 1~'
	'skill or -> and|s~\Qtriggers > 0\E\n(\s*)\Q||\E~triggers > 0\n${1}\&\&~'
	'EQUIVALENT skill ents compares 0 with 2|s~\Qents[1] != ents[2]\E~ents[0] != ents[2]~'
	'skill ents second test inverted|s~\Qents[1] != ents[2]\E~ents[1] == ents[2]~'
	'skill ents first comparison dropped|s~\Q(ents[0] != ents[1] ||\E~(false ||~'
	'skill result inverted|s~\Qif skill_levels {\E~if !skill_levels {~'
	'sp spawns > 1|s~\Qif sp_spawns > 0 {\E~if sp_spawns > 1 {~'
	'coop threshold 2|s~\Qconst MIN_COOP_SPAWN_POINTS: c_int = 3;\E~const MIN_COOP_SPAWN_POINTS: c_int = 2;~'
	'dm threshold 4|s~\Qconst MIN_DM_SPAWN_POINTS: c_int = 5;\E~const MIN_DM_SPAWN_POINTS: c_int = 4;~'
	'thresh floor < 0|s~\Qif current <= 0 {\E~if current < 0 {~'
	'thresh ok > target|s~\Qif current >= target {\E~if current > target {~'
	'thresh partial is failed|s~\Q    MapCheck::Partial\E\n\Q}\E~    MapCheck::Failed\n\}~'
	'dm hang note inverted|s~\Qif dm_spawns != 0 {\E~if dm_spawns == 0 {~'
	'music midi and cd -> or|s~\Qif has_midi && cd != 0 {\E~if has_midi || cd != 0 {~'
	'music midi test inverted|s~\Q} else if has_midi {\E~} else if !has_midi {~'
	'music cd test inverted|s~\Q} else if cd != 0 {\E~} else if cd == 0 {~'
	'title test inverted|s~\Qif buf[0] != 0 {\E~if buf[0] == 0 {~'
	'title message test >= 0|s~\Qif cvt_c(message) > 0 {\E~if cvt_c(message) >= 0 {~'
	'title message saturates|s~\Qif cvt_c(message) > 0 {\E~if (message as c_int) > 0 {~'
	'title control below 31|s~\Qif c < 32 || c == 127 {\E~if c < 31 || c == 127 {~'
	'title DEL kept|s~\Qif c < 32 || c == 127 {\E~if c < 32 || c == 126 {~'
	'title leading space kept|s~\Qif n == 0 || out[n - 1] == b'"'"' '"'"' {\E~if out.get(n.wrapping_sub(1)) == Some(\&b'"'"' '"'"') {~'
	'title doubled space kept|s~\Qif n == 0 || out[n - 1] == b'"'"' '"'"' {\E~if n == 0 {~'
	'title trailing space kept|s~\Qwhile n > 0 && out[n - 1] == b'"'"' '"'"' {\E~while false {~'
	'title writes the last byte|s~\Qwhile n + 1 < outsize\E~while n < outsize~'
	'title not terminated|s~\Q    out[n] = 0;\E~~'
	'title NULL is a crash|s~\Qif src.is_null() {\E~if false {~'
	'sky block on the wrong build|s~\Q    if !f.loading.is_null() {\E\n(\s*)\Qlet mut numskies\E~    if f.loading.is_null() {\n${1}let mut numskies~'
	'sky prefix 2 chars|s~\Qc"sky".as_ptr(), 3)\E~c"sky".as_ptr(), 2)~'
	'sky null slot read|s~\Qtex.is_null() || unsafe { strncmp\E~false || unsafe { strncmp~'
	'sky count > 0|s~\Qif numskies > 1 || oddsized > 0 {\E~if numskies > 0 || oddsized > 0 {~'
	'sky oddsized > 1|s~\Qif numskies > 1 || oddsized > 0 {\E~if numskies > 1 || oddsized > 1 {~'
	'sky width 255|s~\Qtex.width == 256\E~tex.width == 255~'
	'sky height 127|s~\Qtex.height == 128\E~tex.height == 127~'
	'sky size and -> or|s~\Q== 256\E\n(\s*)\Q&&\E~== 256\n${1}||~'
	'sky odd text|s~\Qc"256 x 128 ".as_ptr()\E~c"256x128 ".as_ptr()~'
	'sky odd text on the wrong test|s~\Qif oddsized > 0 {\E~if oddsized > 1 {~'
	'sky list odd test inverted|s~\Qif !sky_256x128(&*tex) {\E~if sky_256x128(&*tex) {~'
	'sky list sizes swapped|s~\Q(*tex).width,\E\n(\s*)\Q(*tex).height,\E~(*tex).height,\n${1}(*tex).width,~'
	'sky list starts at 1|s~^            \Qlet mut i: c_int = 0;\E(?=\n[^\n]*\n\s*while i < unsafe \{ brush::numtextures)~            let mut i: c_int = 1;~m'
	'footer zero test inverted|s~\Qif warnings != 0 {\E~if warnings == 0 {~'
	'footer plural at 2|s~\Qif warnings == 1 {\E~if warnings == 2 {~'
	'footer counts before the checks|s~\Qlet warnings = unsafe { sv.map.mapchecks.warnings };\E~let warnings = unsafe { sv.map.mapchecks.warnings } - 1;~'
	'control: a comment changes nothing the harness sees|s~\Q// SAFETY: both footer formats\E~// SAFETY: both static footer formats~'
)

survived=0 killed=0 equivalent=0 total=0
for m in "${mutants[@]}"; do
	name="${m%%|*}"; sub="${m#*|}"
	target=$src
	if [[ $name == 'shared: '* ]]; then
		target=$shared
		name=${name#shared: }
	elif [[ $name == 'precache: '* ]]; then
		target=$precache
		name=${name#precache: }
	elif [[ $name == 'map: '* ]]; then
		target=$map
		name=${name#map: }
	fi
	before="$work/${target##*/}.orig"
	[ -n "$filter" ] && ! grep -qE -- "$filter" <<<"$name" && continue
	total=$((total + 1))
	perl -0pe "$sub" "$before" >"$target"
	if cmp -s "$target" "$before"; then echo "BROKEN MUTANT (no change): $name" >&2; exit 2; fi
	# MUTANT_DRYRUN=1: only check that every substitution applies
	# and show the first line it changes, so a pattern that lands in a
	# comment rather than the code it names is visible
	if [ "${MUTANT_DRYRUN:-0}" = 1 ]; then
		echo "applies:  $name :: $(diff "$before" "$target" | grep -m1 '^[<>]' | sed 's/^[<>] *//')"
		cp "$before" "$target"
		continue
	fi
	rc=0
	kill_cmd || rc=$?
	cp "$before" "$target"
	if [ "$rc" -eq 2 ]; then echo "(mutant: $name)" >&2; exit 2; fi
	case "$name" in
		EQUIVALENT*|control:*)
			if [ "$rc" -eq 0 ]; then
				echo "equivalent (survived, as proved): $name"
				equivalent=$((equivalent + 1))
			else
				echo "KILLED AN EQUIVALENT: $name -- its proof is wrong" >&2
				grep -E 'MISMATCH|FAIL' "$work/last.log" | head -3 >&2
				survived=$((survived + 1))
			fi ;;
		*)
			if [ "$rc" -eq 0 ]; then
				echo "SURVIVED: $name"
				survived=$((survived + 1))
			else
				why=$(grep -E -m1 'MISMATCH|FAIL' "$work/last.log" || true)
				echo "killed:   $name  [${why:0:110}]"
				killed=$((killed + 1))
			fi ;;
	esac
done
echo "mutants: $total run, $killed killed, $equivalent equivalent (proved), $survived wrong"
[ "$survived" -eq 0 ] || { echo "FAIL: $survived mutant(s) survived or a proof failed" >&2; exit 1; }
echo "PASS"
