# The Redis driver's scripts, verbatim

Every Lua script `redis://` sends with `EVAL`, exactly as sent: the body is given once as a JSON
string (every byte, the leading newline and indentation included) and once as text. Mimir's
differential gate replays them against Valkey; `TODO/2026-11-23-redis-scripts-audit.md` says which
declare every key they touch. Each script lives as a `constexpr` string in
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

## `call`

`RedisDatastore::_call_write`, `kCall`. Write a call's record with every index that names it: the open calls, the ended calls by when they ended, and each subscriber on it. The record goes first, so a server with no memory left refuses the whole. 0 when it was to update a call that is not there.

- KEYS: the record, the open calls, the ended calls (a sorted set), then one per subscriber on the call
- Example KEYS: `athena:call:call-1@example.com`, `athena:index:calls`, `athena:index:calls:ended`, `athena:index:subscriber-calls:sip:alice@example.com`
- ARGV: the Call-ID, the record, `1` to create or `0` to update, when it ended (empty while it is open), the retention in seconds (`0` for ever), the lowest score kept
- Example ARGV: `call-1@example.com`, `{"id":"call-1@example.com"}`, `1`, `1798200000`, `2592000`, `(1795608000`

Body, exactly:

```json
"\n    if ARGV[3] == '0' and redis.call('EXISTS', KEYS[1]) == 0 then return 0 end\n    local closed = ARGV[4] ~= ''\n    if closed and ARGV[5] ~= '0' then\n      redis.call('SET', KEYS[1], ARGV[2], 'EX', ARGV[5])\n    else\n      redis.call('SET', KEYS[1], ARGV[2])\n    end\n    if closed then\n      redis.call('SREM', KEYS[2], ARGV[1])\n      redis.call('ZADD', KEYS[3], ARGV[4], ARGV[1])\n      redis.call('ZREMRANGEBYSCORE', KEYS[3], '-inf', ARGV[6])\n    else\n      redis.call('SADD', KEYS[2], ARGV[1])\n      redis.call('ZREM', KEYS[3], ARGV[1])\n    end\n    for i = 4, #KEYS do\n      redis.call(closed and 'SREM' or 'SADD', KEYS[i], ARGV[1])\n    end\n    return 1\n  "
```

As text:

```lua
    if ARGV[3] == '0' and redis.call('EXISTS', KEYS[1]) == 0 then return 0 end
    local closed = ARGV[4] ~= ''
    if closed and ARGV[5] ~= '0' then
      redis.call('SET', KEYS[1], ARGV[2], 'EX', ARGV[5])
    else
      redis.call('SET', KEYS[1], ARGV[2])
    end
    if closed then
      redis.call('SREM', KEYS[2], ARGV[1])
      redis.call('ZADD', KEYS[3], ARGV[4], ARGV[1])
      redis.call('ZREMRANGEBYSCORE', KEYS[3], '-inf', ARGV[6])
    else
      redis.call('SADD', KEYS[2], ARGV[1])
      redis.call('ZREM', KEYS[3], ARGV[1])
    end
    for i = 4, #KEYS do
      redis.call(closed and 'SREM' or 'SADD', KEYS[i], ARGV[1])
    end
    return 1
```

## `calls to history`

`RedisDatastore::_calls_to_history`, `kMove`. Move ended calls found among the open ones, where a node before contract 25 left them, to the ended calls.

- KEYS: 2, the open calls and the ended calls
- Example KEYS: `athena:index:calls`, `athena:index:calls:ended`
- Example ARGV: `call-1@example.com`, `1798200000` (a Call-ID and when it ended, for each call)

Body, exactly:

```json
"\n    for i = 1, #ARGV, 2 do\n      if redis.call('SISMEMBER', KEYS[1], ARGV[i]) == 1 then\n        redis.call('ZADD', KEYS[2], ARGV[i + 1], ARGV[i])\n        redis.call('SREM', KEYS[1], ARGV[i])\n      end\n    end\n    return #ARGV / 2\n  "
```

As text:

```lua
    for i = 1, #ARGV, 2 do
      if redis.call('SISMEMBER', KEYS[1], ARGV[i]) == 1 then
        redis.call('ZADD', KEYS[2], ARGV[i + 1], ARGV[i])
        redis.call('SREM', KEYS[1], ARGV[i])
      end
    end
    return #ARGV / 2
```

## `presence_put`, `presence_delete` and `subscriber_unregister_flow`

`RedisDatastore::_presence_change` and `_flow_removal`, `kChange`. Write or delete a presence record and move it between its indexes, if
the record still holds what the driver expects. KEYS[1] is the record; each further key is an index. ARGV[1] is the
value expected (empty for no record), ARGV[2] the new value (empty deletes), ARGV[3] the lifetime in seconds, then for
each index key its command, `SADD` or `SREM`, and the member. Returns 1 when done. Otherwise it changes nothing and
returns what the record holds (empty for none), and the driver tries again with that, at most ten times in all.

- KEYS: 1 to 5
- Example KEYS: `athena:presence:subscription:sub-1`, `athena:index:presence:subscription:sip:alice@example.com`, `athena:index:presence-node:node-a`
- Example ARGV: an empty string, `{"kind":"subscription","id":"sub-1","aor":"sip:alice@example.com","node_id":"node-a","content_type":"","body":"","expires_at":1795000000}`, `3600`, `SADD`, `sub-1`, `SADD`, `subscription:sub-1`

`subscriber_unregister_flow` deletes a binding with it, once the driver has read the record and seen that it names the
node and flow given: KEYS are the binding and the subscriber's index of bindings, ARGV the record as read, an empty
string, `0`, `SREM` and the binding's key.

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

## `presence_replace`

`RedisDatastore::_presence_replacement`, `kReplace`. Takes a presence record out and puts another in its place, if it is to have
one, in one step and only while the old one holds what the driver expects. KEYS[1] is the old record; KEYS[2] is the
new one when ARGV[2] is not empty; each further key is an index. ARGV[1] is the value expected, ARGV[2] the new value
(empty for none), ARGV[3] its lifetime in seconds, then for each further key its command and member, two arguments a
key. With a new record the first such pair belongs to KEYS[2] and is two empty strings, which the script skips. Returns
1 when done. Otherwise it changes nothing and returns what the old record holds, and the driver tries again with that,
at most ten times in all; the empty string says the old record is gone, which is final. The first try expects the empty
string, so it only reads.

- KEYS: 1 to 6
- Example KEYS: `athena:presence:publication:tag-1`, `athena:presence:publication:tag-2`, `athena:index:presence:publication:sip:alice@example.com`, `athena:index:presence:publication:sip:alice@example.com`
- Example ARGV: `{"kind":"publication","id":"tag-1","aor":"sip:alice@example.com","node_id":"","content_type":"application/pidf+xml","body":"","expires_at":1795000000}`, `{"kind":"publication","id":"tag-2","aor":"sip:alice@example.com","node_id":"","content_type":"application/pidf+xml","body":"","expires_at":1795000600}`, `600`, an empty string, an empty string, `SREM`, `tag-1`, `SADD`, `tag-2`

Body, exactly:

```json
"\n    local held = redis.call('GET', KEYS[1]) or ''\n    if held == '' or held ~= ARGV[1] then return held end\n    local first = 2\n    if ARGV[2] ~= '' then\n      redis.call('SET', KEYS[2], ARGV[2], 'EX', ARGV[3])\n      first = 3\n    end\n    redis.call('DEL', KEYS[1])\n    for i = first, #KEYS do redis.call(ARGV[2 * i], KEYS[i], ARGV[2 * i + 1]) end\n    return 1\n  "
```

As text:

```lua
    local held = redis.call('GET', KEYS[1]) or ''
    if held == '' or held ~= ARGV[1] then return held end
    local first = 2
    if ARGV[2] ~= '' then
      redis.call('SET', KEYS[2], ARGV[2], 'EX', ARGV[3])
      first = 3
    end
    redis.call('DEL', KEYS[1])
    for i = first, #KEYS do redis.call(ARGV[2 * i], KEYS[i], ARGV[2 * i + 1]) end
    return 1
```
