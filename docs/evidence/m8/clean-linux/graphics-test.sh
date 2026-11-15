#!/bin/bash
# Inside the Arch root with only Mesa, libglvnd and Wayland/X11 client libraries added.
set -u
G=/opt/GameEngine; O=/out; cd /tmp
echo "== libraries gefps loads at run time"; ldd $G/bin/gefps | awk '{print $1, $3}' | grep -v vdso
for i in 1 2; do printf '%s %s\n' $i $(head -c32 /dev/urandom | od -An -tx1 | tr -d ' \n'); done > accounts.txt
export GE_SERVER_KEY=$(head -c32 /dev/urandom | od -An -tx1 | tr -d ' \n')
$G/bin/geserver --accounts accounts.txt --port 7798 --bots --round-seconds 60 < /dev/null > $O/gfx-server.log 2>&1 &
SRV=$!
for i in $(seq 1 100); do grep -q "^listening" $O/gfx-server.log && break; sleep 0.1; done
ID=$(grep -o "identity=[0-9a-f]*" $O/gfx-server.log | cut -d= -f2)
$G/bin/gefps --connect 127.0.0.1:7798 --accounts accounts.txt --account 1 --server-key $ID --autoplay \
    --no-settings --language es --screenshot $O/clean-gefps.png --screenshot-at 8 --timeout 30 \
    --crash-dir $O/crashes > $O/gfx-client.log 2>&1
echo "gefps rc=$?"
grep -E "RHI initialized|Screenshot saved|Window created" $O/gfx-client.log
kill -INT $SRV; wait $SRV; echo "geserver rc=$?"
