# The Redis driver's scripts, verbatim

Every Lua script `redis://` sends with `EVAL`, exactly as sent: the body is given once as a JSON
string (every byte, the leading newline and indentation included) and once as text. Mimir's
differential gate replays them against Valkey; `TODO/2026-11-23-redis-scripts-audit.md` says which
declare every key they touch. Each script lives as a `static constexpr` string in
`src/datastores/redis_datastore.cpp`; a change to one changes this file in the same commit.

The driver sends `EVAL <body> <numkeys> <keys...> <args...>`, every argument a bulk string.

## `lease`

`RedisDatastore::lease`, `kTake`. A trunk's lease: take it if free, renew it if this node holds it.

- KEYS: 1
- Example KEYS: `athena:lease:trunk:acme`
- Example ARGV: `node-a`, `120`

Body, exactly:

```json
"\n    local held = redis.call('GET', KEYS[1])\n    if not held then redis.call('SET', KEYS[1], ARGV[1], 'EX', ARGV[2]) return 1 end\n    if held == ARGV[1] then redis.call('EXPIRE', KEYS[1], ARGV[2]) return 1 end\n    return 0\n  "
```

As text:

```lua
    local held = redis.call('GET', KEYS[1])
    if not held then redis.call('SET', KEYS[1], ARGV[1], 'EX', ARGV[2]) return 1 end
    if held == ARGV[1] then redis.call('EXPIRE', KEYS[1], ARGV[2]) return 1 end
    return 0
```

## `counter_add`

`RedisDatastore::counter_add`, `kAdd`. A shared counter: add, start its window on the first add, remove it when it comes back to nothing with no window.

- KEYS: 1
- Example KEYS: `athena:counter:calls:example.com`
- Example ARGV: `1`, `0`

Body, exactly:

```json
"\n    local value = redis.call('INCRBY', KEYS[1], ARGV[1])\n    local lapses = redis.call('TTL', KEYS[1])\n    if tonumber(ARGV[2]) > 0 and lapses < 0 then redis.call('EXPIRE', KEYS[1], ARGV[2]) end\n    if value == 0 and lapses < 0 and tonumber(ARGV[2]) == 0 then redis.call('DEL', KEYS[1]) end\n    return value\n  "
```

As text:

```lua
    local value = redis.call('INCRBY', KEYS[1], ARGV[1])
    local lapses = redis.call('TTL', KEYS[1])
    if tonumber(ARGV[2]) > 0 and lapses < 0 then redis.call('EXPIRE', KEYS[1], ARGV[2]) end
    if value == 0 and lapses < 0 and tonumber(ARGV[2]) == 0 then redis.call('DEL', KEYS[1]) end
    return value
```

## `call subscriber index`

`RedisDatastore::_index_call_subscribers`, `kIndex`. Add the call to, or remove it from, the index of every subscriber on it (1 adds, 0 removes).

- KEYS: one per subscriber on the call
- Example KEYS: `athena:index:subscriber-calls:sip:alice@example.com`, `athena:index:subscriber-calls:sip:bob@example.com`
- Example ARGV: `call-1@example.com`, `1`

Body, exactly:

```json
"\n    for _, key in ipairs(KEYS) do\n      if ARGV[2] == '1' then redis.call('SADD', key, ARGV[1]) else redis.call('SREM', key, ARGV[1]) end\n    end\n    return #KEYS\n  "
```

As text:

```lua
    for _, key in ipairs(KEYS) do
      if ARGV[2] == '1' then redis.call('SADD', key, ARGV[1]) else redis.call('SREM', key, ARGV[1]) end
    end
    return #KEYS
```

## `location_remove_on_flow`

`RedisDatastore::location_remove_on_flow`, `kRemove`. A binding whose flow has closed (RFC 5626 section 7): remove it and its index entry only while it still names this node and flow.

- KEYS: 2
- Example KEYS: `athena:location:7:alice:df7jal23ls0d.invalid:0`, `athena:index:locations:7`
- Example ARGV: `node-a`, `ws://192.0.2.10:50123`

Body, exactly:

```json
"\n    local stored = redis.call('GET', KEYS[1])\n    if not stored then return 0 end\n    local ok, binding = pcall(cjson.decode, stored)\n    if not ok or binding.node_id ~= ARGV[1] or binding.flow_id ~= ARGV[2] then return 0 end\n    redis.call('DEL', KEYS[1])\n    redis.call('SREM', KEYS[2], KEYS[1])\n    return 1\n  "
```

As text:

```lua
    local stored = redis.call('GET', KEYS[1])
    if not stored then return 0 end
    local ok, binding = pcall(cjson.decode, stored)
    if not ok or binding.node_id ~= ARGV[1] or binding.flow_id ~= ARGV[2] then return 0 end
    redis.call('DEL', KEYS[1])
    redis.call('SREM', KEYS[2], KEYS[1])
    return 1
```

## `presence_put` and `presence_delete`

`RedisDatastore::_presence_change`, `kChange`. Write or delete a presence record and move it between its indexes, if
the record still holds what the driver expects. KEYS[1] is the record; each further key is an index. ARGV[1] is the
value expected (empty for no record), ARGV[2] the new value (empty deletes), ARGV[3] the lifetime in seconds, then for
each index key its command, `SADD` or `SREM`, and the member. Returns 1 when done. Otherwise it changes nothing and
returns what the record holds (empty for none), and the driver tries again with that, at most ten times in all.

- KEYS: 1 to 5
- Example KEYS: `athena:presence:subscription:sub-1`, `athena:index:presence:subscription:sip:alice@example.com`, `athena:index:presence-node:node-a`
- Example ARGV: an empty string, `{"kind":"subscription","id":"sub-1","aor":"sip:alice@example.com","node_id":"node-a","content_type":"","body":"","expires_at":1795000000}`, `3600`, `SADD`, `sub-1`, `SADD`, `subscription:sub-1`

Body, exactly:

```json
"\n    local held = redis.call('GET', KEYS[1]) or ''\n    if held ~= ARGV[1] then return held end\n    if ARGV[2] == '' then redis.call('DEL', KEYS[1]) else redis.call('SET', KEYS[1], ARGV[2], 'EX', ARGV[3]) end\n    for i = 2, #KEYS do redis.call(ARGV[2 * i], KEYS[i], ARGV[2 * i + 1]) end\n    return 1\n  "
```

As text:

```lua
    local held = redis.call('GET', KEYS[1]) or ''
    if held ~= ARGV[1] then return held end
    if ARGV[2] == '' then redis.call('DEL', KEYS[1]) else redis.call('SET', KEYS[1], ARGV[2], 'EX', ARGV[3]) end
    for i = 2, #KEYS do redis.call(ARGV[2 * i], KEYS[i], ARGV[2 * i + 1]) end
    return 1
```
