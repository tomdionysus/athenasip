# Quick Start - A Conference Room

A conference room is a number or a name that several people dial to talk together: three
colleagues dial `conf-sales` and are in one call. The node does not mix the audio itself.
It sends every call to a room to a *focus* (RFC 4579), a conference server that does, and
keeps track of who is in which room. This guide uses FreeSWITCH as the focus, and the
standard scripts, with no Lua written.

You need:

- A running node with a realm and subscribers who can call, as in
  [One node by hand](one-node.md) or [A server on Linux](linux-server.md). Here the realm
  is `example.com`.
- A user with the `manage-trunks` role ([Your first trunk](first-trunk.md#2-a-user-who-may-manage-trunks)).
- A FreeSWITCH the node can reach, here `freeswitch.example` at `10.0.0.5`, with its
  `conference` module loaded, which it is by default.

## 1. Run the standard scripts

Rooms are decided by the routing policy, so the node must run `lua://`. `builtin://`
does not route rooms. Without a script of your own, the standard one handles rooms as it
is:

```yaml
policy:
  url: "lua://"
```

A node already set up as in [Your first trunk](first-trunk.md#1-turn-on-the-trunk-script)
needs no change: `athenasip.trunks` hands rooms to the standard script. Check the
configuration, then restart, since a change of `policy.url` takes a restart:

```
sudo -u athenasip athenasip --config /etc/athenasip/config.yaml --check
sudo systemctl restart athenasip
```

## 2. Set up FreeSWITCH

Give FreeSWITCH an extension that puts every call to a room into a conference of the same
name. Calls from the node come in on FreeSWITCH's `external` profile, port 5080, whose
calls go to the `public` context. Put this in
`/etc/freeswitch/dialplan/public/00_athenasip_rooms.xml`:

```xml
<include>
  <extension name="athenasip-rooms">
    <condition field="destination_number" expression="^(conf-.+)$">
      <action application="answer"/>
      <action application="conference" data="$1@default"/>
    </condition>
  </extension>
</include>
```

then run `fs_cli -x reloadxml`. The `external` profile does not ask callers for a
password, so let only the node reach port 5080, with a firewall on the FreeSWITCH host.

## 3. Make FreeSWITCH the focus

A focus is a trunk whose `focus` attribute names the prefix that makes a URI a room:

```
curl -X POST "$ATHENA_API/trunks" \
  -H "Authorization: Bearer $ATHENA_ADMIN_TOKEN" \
  -H "Content-Type: application/json" \
  -d '{
    "name": "rooms",
    "uri": "sip:freeswitch.example:5080",
    "inbound_addresses": ["10.0.0.5/32"],
    "attributes": {
      "focus": {"prefix": "conf-", "realms": ["example.com"]}
    }
  }'
```

| | |
|---|---|
| `uri` | Where the focus answers: FreeSWITCH's `external` profile |
| `inbound_addresses` | Where the focus's own requests come from |
| `prefix` | A user part that starts with it is a room: `conf-sales`, `conf-board` |
| `realms` | The realms whose URIs it serves. Leave it out for every realm. |

Every room the prefix names exists as soon as someone dials it: there is nothing to create
for each one. No subscriber may have a name that starts with the prefix, and a phone that
tries to register as a room is refused 403.

### A prefix phones can dial

Desk phones cannot dial letters. A numeric prefix such as `8` makes `8100`, `8200` and
every other number starting with `8` a room:

```json
"focus": {"prefix": "8", "realms": ["example.com"]}
```

with `expression="^(8\d+)$"` in the FreeSWITCH extension. The prefix takes the numbers it
starts, so pick one that no subscriber's number and no number dialled out through a
carrier begins with, emergency numbers included. A UK caller dials national numbers with a
leading `0`, so `8` is free there, but not `9`, which starts `999`.

## 4. Check it

```
curl "$ATHENA_API/focuses" -H "Authorization: Bearer $ATHENA_ADMIN_TOKEN"
```

lists `rooms` with its prefix and realms. `athenasip --check-trunks` sends the focus an
OPTIONS, as it does a carrier, and says what it answered.

## 5. Call the room

Dial `conf-sales` from two or three phones or browsers. Each caller is in the same
conference, and FreeSWITCH plays a tone as each one joins.

```
curl "$ATHENA_API/conferences" -H "Authorization: Bearer $ATHENA_ADMIN_TOKEN"
```

lists `sip:conf-sales@example.com` with each call in it, while anyone is there. The roster
FreeSWITCH itself keeps, with who is muted, is still to come.

A desk phone's BLF key for `conf-sales` lights while anyone is in the room
([BLF on a desk phone](blf.md)).

## When it does not work

| What happens | Look for |
|---|---|
| A call to the room is refused 404 | The node took the room for a subscriber: check `policy.url` is `lua://`, the prefix, and that the realm is in `realms` |
| A numeric room goes out to a carrier, or is refused `No trunk carries 8100` | A node older than 0.15.0, whose trunk script took numbers before rooms |
| The call is refused 404 or 480 by FreeSWITCH | The extension did not match: `fs_cli` shows the destination number it was given, which is the room as dialled |
| The call rings and then drops | FreeSWITCH could not reach the node to answer: the node's address and port must be reachable from FreeSWITCH, and `sip.public_address` set when the node is behind NAT |
| No audio | [Troubleshooting](../troubleshooting.md#one-way-or-no-audio), as for any call |
