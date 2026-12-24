#!/bin/bash
# Runs inside the pristine Arch bootstrap root: /opt/GameEngine is the package.
set -u
G=/opt/GameEngine; O=/out; cd /tmp
echo "== system"; head -1 /etc/os-release; ldd --version | head -1
echo "== libraries geserver resolves"; ldd $G/bin/geserver | awk '{print $1, $3}'
echo "== libraries gefps resolves"; ldd $G/bin/gefps | awk '{print $1, $3}'
for i in 1 2 3 4; do printf '%s %s\n' $i $(head -c32 /dev/urandom | od -An -tx1 | tr -d ' \n'); done > accounts.txt
export GE_SERVER_KEY=$(head -c32 /dev/urandom | od -An -tx1 | tr -d ' \n')
$G/bin/geserver --accounts accounts.txt --port 7799 --bots --rounds 1 --round-seconds 20 --buy-seconds 1 \
    --exit-after-match --record $O/clean --crash-dir $O/crashes --mod $G/share/GameEngine/mods/announcer.lua \
    < /dev/null > $O/server.log 2>&1 &
SRV=$!
for i in $(seq 1 100); do grep -q "^listening" $O/server.log && break; sleep 0.1; done
ID=$(grep -o "identity=[0-9a-f]*" $O/server.log | cut -d= -f2)
$G/bin/geclients --accounts accounts.txt --port 7799 --count 4 --timeout 120 --server-key $ID > $O/clients.log 2>&1
echo "geclients rc=$?"
wait $SRV; echo "geserver rc=$?"
grep -E "^mod announcer|match finished" $O/server.log | head -4
$G/bin/gedemo $O/clean.0.gedemo; echo "gedemo rc=$?"
$G/bin/m7_capture --mode both --seconds 2 --warmup 0.5 --strict --quiet --output $O/capture; echo "m7_capture rc=$?"
$G/bin/geserver --crash-dir $O/crashes --crash-test segv > /dev/null 2>&1; echo "crash test rc=$? reports=$(ls $O/crashes | wc -l)"
