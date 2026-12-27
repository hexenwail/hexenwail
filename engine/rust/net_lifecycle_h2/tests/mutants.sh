#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# shellcheck source-path=SCRIPTDIR
source "$(dirname "$0")/../../net_dispatch_h2/tests/mutate.sh"
mutant port-precedence 's/let mut i = COM_CheckParm(c"-port"/let mut i = COM_CheckParm(c"-udpport"/'
mutant missing-port 's/ignoring -port argument/bad -port argument/'
mutant socket-pool 's/H2Net_MaxClientsLimit(), !dedicated()/H2Net_MaxClientsLimit() - 1, !dedicated()/'
mutant registration 's/Cvar_RegisterVariable(\&raw mut hostname);/Cvar_RegisterVariable(\&raw mut net_allowmultiple);/'
mutant driver-failure 's/init.unwrap()() != -1/init.unwrap()() > 0/'
mutant dedicated-listen 's/unsafe fn listening() -> bool { true }/unsafe fn listening() -> bool { false }/'
mutant fatal-message 's/Network not available!/Network unavailable!/'
mutant fatal-return 's/if !available \&\& dedicated()/if false/'
mutant socket-drain 's/while !net_activeSockets.is_null()/if !net_activeSockets.is_null()/'
mutant shutdown 's/(\*driver(net_driverlevel)).initialized = 0;/(*driver(net_driverlevel)).initialized = 1;/'
mutant port-limit 's/1..=65534/1..=65535/'
mutant maxplayers 's/let limit = H2Net_MaxClientsLimit();/let limit = H2Net_MaxClientsLimit() + 1;/'
mutant server-active 's/if H2Dgram_ServerActive() != 0/if false/'
mutant listen-queue 's/Cbuf_AddText(c"listen 1/Cbuf_AddText(c"listen 0/'
mutant retry 's/START < 0.5/START <= 0.5/'
mutant poll-deadline 's/START < 1.5/START <= 1.5/'
mutant local-search 's/slistLocal != 0/slistLocal == 0/'
mutant equal-names 's/name.as_ptr()) < 0/name.as_ptr()) <= 0/'
mutant row-width 's/%-11.11s/%-10.10s/'
echo "killed $killed lifecycle mutants"
