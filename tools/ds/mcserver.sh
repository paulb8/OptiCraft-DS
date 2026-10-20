#!/bin/sh
# A vanilla 1.2.5 server on this PC for testing multiplayer, reachable only
# from this PC (127.0.0.1:25565; 10.64.0.1 from inside melonDS).
#   tools/ds/mcserver.sh start|stop|log|cmd "<console command>"
# The jar is Mojang's own, fetched once from their download server into
# .dsrun/mcserver/. Needs Java 8-17 (JAVA=... to point at one).
W="$(cd "$(dirname "$0")/../.." && pwd)"
D="$W/.dsrun/mcserver"
JAVA="${JAVA:-/usr/lib/jvm/java-17-openjdk/bin/java}"
mkdir -p "$D"; cd "$D" || exit 1
case "$1" in
start)
    [ -f server.jar ] || curl -s -o server.jar \
        https://launcher.mojang.com/v1/objects/d8321edc9470e56b8ad5c67bbd16beba25843336/server.jar
    [ -f server.properties ] || printf '%s\n' server-ip=127.0.0.1 server-port=25565 online-mode=false \
        view-distance=3 level-seed=dsport max-players=4 difficulty=1 > server.properties
    [ -p console ] || mkfifo console
    # The fifo is held open so the server's console does not see end-of-file.
    (tail -f /dev/null > console & echo $! > holder.pid; "$JAVA" -Xmx512M -jar server.jar nogui < console > server.log 2>&1 & echo $! > server.pid)
    sleep 12; tail -2 server.log ;;
stop)
    [ -f server.pid ] && kill "$(cat server.pid)" 2>/dev/null
    [ -f holder.pid ] && kill "$(cat holder.pid)" 2>/dev/null
    rm -f server.pid holder.pid ;;
log) tail -${2:-30} server.log ;;
cmd) echo "$2" > console ;;
*) echo "usage: $0 start|stop|log|cmd \"<command>\"" ;;
esac
