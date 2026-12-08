#!/usr/bin/env python3
"""sv_maxdatagram caps the per-frame unreliable datagram (GitHub #82).

Default 0 = no cap beyond connection and protocol, so nothing changes unless
set.  When set it applies to every connection, local included (it is also
the test lever for sv_netsort's shedding, which stock maps never reach),
after the protocol clamp, floored at 1024 so the svc_clear_edicts reserve
leaves room.  Measured: demo1 + 600 item_health in view, first full update
3678 B / 621 entities uncapped, 660 B / 108 at 1400, 336 B / 54 at 1100,
the rest arriving over the next frames; reliable signon untouched.
"""
from pathlib import Path
import re
import sys

src = (Path(__file__).resolve().parents[1] / "engine/hexen2/sv_main.c").read_text()
errors = []
# SV_Init is Rust now (#469 slice F): the cvar is still sv_main.c's, and
# sv_main_init.rs registers it through the address sv_main_target.c hands over.
root = Path(__file__).resolve().parents[1]
init_rs = (root / "engine/rust/src/sv_main_init.rs").read_text()
target_c = (root / "engine/rust/sv_main_target.c").read_text()
if 'cvar_t	sv_maxdatagram		= {"sv_maxdatagram", "0", CVAR_NONE};' not in src or \
   "Cvar_RegisterVariable(f.sv_maxdatagram);" not in init_rs or \
   "&max_edicts, &sv_maxdatagram," not in target_c:
    errors.append("sv_maxdatagram must be registered, default 0 (no cap)")
if "#define	SV_MAXDATAGRAM_FLOOR	MAX_DATAGRAM_OLD" not in src:
    errors.append("the cap must be floored at MAX_DATAGRAM_OLD (1024)")
# SV_SendClientDatagram is Rust now (#469 slice C): its C original was moved
# verbatim into the harness fixture, which still holds the shape below, and
# the port (checked after the C body) must hold the same ordering.
dg_c = (Path(__file__).resolve().parents[1] / "engine/rust/sv_main/tests/sv_main_datagram_h2.c").read_text()
fn = re.search(r"static qboolean SV_SendClientDatagram \(client_t \*client\)\s*\{(.*?)\n\}", dg_c, re.S)
body = fn.group(1) if fn else ""
cap = body.find("if (sv_maxdatagram.integer > 0)")
if cap < 0:
    errors.append("SV_SendClientDatagram must apply sv_maxdatagram")
else:
    if cap < body.find("SV_MaxDatagram ()") or cap > body.find("SZ_Init (&msg, buf, wire);"):
        errors.append("the cap must come after the protocol clamp and before the buffer is sized")
    if "NET_IsLocalConnection" in body[cap:body.find("SZ_Init (&msg, buf, wire);")]:
        errors.append("the cap must apply to local connections too (test lever)")
    if "if (cap < SV_MAXDATAGRAM_FLOOR)" not in body[cap:]:
        errors.append("the cap must honour SV_MAXDATAGRAM_FLOOR")
dg_rs = (Path(__file__).resolve().parents[1] / "engine/rust/src/sv_main_datagram.rs").read_text()
rfn = re.search(r"unsafe fn send_client_datagram\(client: \*mut u8\) -> c_int \{(.*?)\n\}", dg_rs, re.S)
rbody = rfn.group(1) if rfn else ""
rcap = rbody.find("let cap0 = SvMain_MaxDatagramCvar();")
rinit = rbody.find("SZ_Init(&mut msg, buf.as_mut_ptr(), wire);")
if rcap < 0 or "if cap0 > 0 {" not in rbody:
    errors.append("sv_main_datagram.rs: send_client_datagram must apply sv_maxdatagram")
else:
    if rcap < rbody.find("SV_MaxDatagram()") or rcap > rinit:
        errors.append("sv_main_datagram.rs: the cap must come after the protocol clamp and before the buffer is sized")
    if "NET_IsLocalConnection" in rbody[rcap:rinit]:
        errors.append("sv_main_datagram.rs: the cap must apply to local connections too (test lever)")
    if "if cap < sv_maxdatagram_floor() {" not in rbody[rcap:rinit]:
        errors.append("sv_main_datagram.rs: the cap must honour the MAX_DATAGRAM_OLD floor")

# The svc_clear_edicts reserve: worst case (512 B) until a measuring pass has
# counted the removals, then exact.  At 1400 the first full update went from
# 660 B / 108 entities to 1133-1396 B / 188-239.  Removals verified by
# teleporting away from 621 visible entities: 255 + deferred 365 + 110, no
# warning, same under cap and without.
# SV_PrepareClientEntities is Rust now (#469 slice B): its C original was
# moved verbatim into the harness fixture, which still holds the shape
# below, and the port must hold the same four things.
ents = (Path(__file__).resolve().parents[1] / "engine/rust/sv_main/tests/sv_main_ents_h2.c").read_text()
pe = re.search(r"static void SV_PrepareClientEntities \(.*?\n\}", ents, re.S)
pe = pe.group(0) if pe else ""
if "int			trailer_reserve = DATAGRAM_TRAILER_RESERVE;" not in pe:
    errors.append("the trailer reserve must start at the worst case")
if "trailer_reserve = 2 + 2 * NumToRemove;" not in pe or \
   pe.find("trailer_reserve = 2 + 2 * NumToRemove;") > pe.find("budget = msg->maxsize - trailer_reserve - msg->cursize;"):
    errors.append("the measuring pass must size the reserve from the removals it counted, before the budget")
if "cursize + bytes + trailer_reserve > msg->maxsize" not in pe or "cursize + bytes + DATAGRAM_TRAILER_RESERVE" in pe:
    errors.append("the write-pass guard must use trailer_reserve")
if "if (msg->cursize + 2 + 2 * NumToRemove > msg->maxsize)" not in pe:
    errors.append("the trailer must be checked against the room left before it is written")

rs = (Path(__file__).resolve().parents[1] / "engine/rust/src/sv_main_ents.rs").read_text()
pr = re.search(r'pub unsafe extern "C" fn SV_PrepareClientEntities\(.*?\n\}', rs, re.S)
pr = pr.group(0) if pr else ""
if "let mut trailer_reserve: c_int = 2 + 2 * f.max_clear_edicts_per_msg;" not in pr:
    errors.append("sv_main_ents.rs: the trailer reserve must start at the worst case")
measured = pr.find("trailer_reserve = 2 + 2 * num_to_remove as c_int;")
if measured < 0 or measured > pr.find("let budget = (*msg).maxsize - trailer_reserve - (*msg).cursize;"):
    errors.append("sv_main_ents.rs: the measuring pass must size the reserve from the removals it counted, before the budget")
if "cursize + bytes + trailer_reserve > (*msg).maxsize" not in pr:
    errors.append("sv_main_ents.rs: the write-pass guard must use trailer_reserve")
if "if (*msg).cursize + 2 + 2 * num_to_remove as c_int > (*msg).maxsize {" not in pr:
    errors.append("sv_main_ents.rs: the trailer must be checked against the room left before it is written")

if errors:
    sys.exit("FAIL:\n  " + "\n  ".join(errors))
print("PASS sv_maxdatagram caps the per-frame datagram, default off (#82)")
