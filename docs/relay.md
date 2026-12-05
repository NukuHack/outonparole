# Internet multiplayer

## Direct connection

A reachable host starts **Multiplayer → Host lobby** and selects **Enter city**. Friends open **Join by address** and enter the host's reachable IPv4 address. The game uses UDP 39721 by default. For players on the same network, **Find LAN lobby** can discover the game.

## Private relay

For different networks where the host cannot accept inbound connections, run the included relay on a Linux or Windows machine with a reachable public IPv4 address and UDP 39721 permitted. The relay is a single C file with no dependencies beyond a C compiler. Build it once with `cc -O2 -o relay tools/relay.c` (on Windows with MinGW, add `-lws2_32 -lbcrypt`), or run `make relay` to get `build/tools/relay`. Clients still use the normal game executable.

    ./relay --advertise YOUR_RELAY_IPV4

The process prints a private invite. The host pastes the invite into **Host via relay** and selects **Enter city**. Friends paste it into **Join via relay** and enter when the city opens. Only the relay needs to accept incoming traffic. Keep the invite inside your group. Restart the relay for a new invite. The relay handles a single room, expires inactive connections, and routes only Out on Parole datagrams. Run it on a server you control or trust.

A custom port is supported with the relay's --port and the game's --net-port. Use a server near the players for lower latency. The game does not include a hosted public relay.

## What the session shares

Up to eight players can see one another walk and drive. The host publishes traffic and time of day. Each local player has independent missions, jobs, garage inventory and progress. The multiplayer save is separate from the solo checkpoint. Use **Pause → Save Game** before leaving. Remote player cars are visual replicas, so collisions and damage remain local. Guests can summon their own vehicle with **F3**.

The game uses the same principle as a [relayed ICE candidate](https://www.rfc-editor.org/rfc/rfc8445.html) to connect endpoints that initiate outbound traffic. This is a private game-specific datagram relay.
