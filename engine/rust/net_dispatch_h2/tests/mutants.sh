#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# shellcheck source-path=SCRIPTDIR
source "$(dirname "$0")/mutate.sh"
mutant dedicated-loop 's/!cfg!(feature = "h2ded_target") \&\& index == 0/index == 0/'
mutant initialized 's/if (\*d).initialized != 0/if true/'
mutant cached-address 's/return Some((\*entry).cname.as_ptr());/return Some(host);/'
mutant silent-search 's/slistSilent = named as c_int;/slistSilent = 0;/'
mutant fallback 's/net_connect_no_response = 0;/net_connect_no_response = 1;/'
mutant listen 's/net_listening == 0/net_listening == 1/'
mutant disconnected 's/%s: disconnected socket/%s: closed socket/'
mutant timeout 's/last_message_time > net_messagetimeout/last_message_time >= net_messagetimeout/'
mutant receive-counter 's/2 => unreliableMessagesReceived/2 => messagesReceived/'
mutant send-counter 's/if result == 1 \&\& !is_loop/if result > 0 \&\& !is_loop/'
mutant unreliable-driver 's/else { (\*d).send_unreliable_message }/else { (*d).send_message }/'
mutant payload-limit 's/else { MAX_DATAGRAM as c_int }/else { MAX_DATAGRAM as c_int - 1 }/'
mutant active-clients 's/H2Dgram_ClientActive(i as c_int) != 0/true/'
mutant ack 's/\*stage = Stage::AwaitingAck;/\*stage = Stage::Done;/'
mutant deadline 's/start > blocktime/start >= blocktime/'
echo "killed $killed dispatch mutants"
