#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# shellcheck source-path=SCRIPTDIR
source "$(dirname "$0")/../../net_dispatch_h2/tests/mutate.sh"
mutant port-precedence 's/\[c"-port", c"-udpport"\]/[c"-udpport", c"-udpport"]/'
mutant missing-port 's/ignoring -port argument/bad -port argument/'
mutant socket-pool 's/svs.maxclientslimit, !dedicated()/svs.maxclientslimit - 1, !dedicated()/'
mutant registration 's/Cvar_RegisterVariable(\&raw mut hostname);/Cvar_RegisterVariable(\&raw mut net_allowmultiple);/'
mutant driver-failure 's/init.unwrap()() } != -1/init.unwrap()() } > 0/'
mutant dedicated-listen 's/unsafe fn listening() -> bool { true }/unsafe fn listening() -> bool { false }/'
mutant fatal-message 's/Network not available!/Network unavailable!/'
mutant fatal-return 's/if !available \&\& unsafe { dedicated() }/if false/'
mutant socket-drain 's/while let Some(head)/if let Some(head)/'
mutant shutdown 's/(\*driver(net_driverlevel)).initialized = 0/(*driver(net_driverlevel)).initialized = 1/'
mutant port-limit 's/1..=65534/1..=65535/'
mutant maxplayers 's/let limit = unsafe { svs.maxclientslimit };/let limit = unsafe { svs.maxclientslimit } + 1;/'
mutant server-active 's/if unsafe { crate::server_client_h2::sv.active != 0 }/if false/'
mutant listen-queue 's/c"listen 1/c"listen 0/'
mutant retry 's/elapsed < 0.5/elapsed <= 0.5/'
mutant poll-deadline 's/elapsed < 1.5/elapsed <= 1.5/'
mutant local-search 's/slistLocal != 0/slistLocal == 0/'
mutant equal-names 's/\.lt(name(/.le(name(/'
mutant row-width 's/%-11.11s/%-10.10s/'
echo "killed $killed lifecycle mutants"
