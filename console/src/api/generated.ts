// Generated from docs/api/openapi.yaml by `npm run generate:api`. Change the document, not this file.

/** One request, and the type of what answers it. `answer` is never set: it carries the type. */
export interface ApiRequest<Answer> {
  readonly method: 'GET' | 'PUT' | 'POST' | 'DELETE';
  /** Below `/api/v1`, its parameters encoded. */
  readonly path: string;
  readonly body?: unknown;
  readonly answer?: Answer;
}

/** A path parameter as one segment, whatever `@` or `/` it holds. */
function segment(value: string | number): string {
  return encodeURIComponent(value);
}

/** The query string, without what was not given. */
function search(query: Record<string, string | number | boolean | undefined>): string {
  const given = Object.entries(query).filter(([, value]) => value !== undefined);
  return given.length ? `?${given.map(([name, value]) => `${name}=${encodeURIComponent(value!)}`).join('&')}` : '';
}

export type ClientConfig = {
  /**
   * The secure WebSocket to signal over. Absent when this node has no `wss`
   * listener.
   */
  websocket_uri?: string;
  /** Every SIP transport this node serves, the same list `/nodes` gives. */
  transports: Array<NodeTransport>;
  /** Shaped as `RTCIceServer`, to be handed to `RTCPeerConnection` unchanged. */
  ice_servers: Array<{
    urls: string;
    /**
     * Present for a `turn:` entry when a shared secret is configured: the
     * credential's expiry in Unix seconds, optionally followed by a name.
     */
    username?: string;
    /** Present with `username`. base64 of HMAC-SHA1 over it. */
    credential?: string;
    /** Unix seconds. The credential stops working by itself. */
    expires_at?: number;
  }>;
  /** The nodes to fail over to, this one first, then the others that are up. */
  nodes: Array<Node>;
  /** Every node's secure WebSocket, in the order of `nodes`. */
  websocket_uris: Array<string>;
  /** What the realm expects of a client. */
  realm: {
    name: string;
    /** RFC 4579. The rooms a client may dial, as the prefix of each conference focus serving the realm: a URI whose user part starts with it is a room. The realm's own rooms come first, with an empty `trunk`, since this node is their focus (`attributes.conference.prefix`); then each focus trunk's. Empty when the realm has no focus. */
    conferences: Array<{
      prefix: string;
      /** The focus trunk's name; empty for the realm's own rooms */
      trunk: string;
    }>;
    /**
     * RFC 3261 10.3 step 7: the lifetime granted when a client asks for none, and the
     * shortest taken (0 for no minimum).
     */
    registration: {
      expires: number;
      minimum: number;
    };
    /** RFC 5626 4.2. How many flows to keep, each to a different node. */
    outbound: {
      flows: number;
    };
    /** RFC 8599. The push services this node runs; empty for none. */
    push: Array<{
      /** The `pn-provider` value */
      service: string;
      /** For `webpush`, the VAPID public key to subscribe with (RFC 8292). */
      vapid?: string;
      /** The shortest registration that is accepted with push. */
      minimum_expires: number;
    }>;
  };
};

export type LoginRequest = {
  /** Matched case-insensitively */
  username: string;
  password: string;
};

export type LoginResponse = {
  /** 64 hex characters. Given out here once and never retrievable again. */
  token: string;
  /**
   * Unix seconds, from `http.api.session_lifetime`. The session also ends after
   * `http.api.session_idle` seconds without use, which is not reported here.
   */
  expires_at: number;
  /** Empty for a user that holds none */
  roles: Array<Role>;
};

/** Who a credential is. `kind` is always `user`. */
export type Session = {
  kind: 'user';
  roles: Array<Role>;
  /** In the spelling the user was created with */
  username: string;
  /** May be empty */
  display_name: string;
  /** Unix seconds */
  expires_at: number;
};

/**
 * A permission, not a rank. No role implies another, and no role covers
 * everything.
 */
export type Role = 'view-cluster-status' | 'manage-admin-users' | 'manage-realms' | 'manage-realm-subscribers' | 'manage-cluster' | 'manage-trunks';

export type TrunkWrite = {
  name?: string;
  /** Where calls and the REGISTER go, located by RFC 3263 */
  uri?: string;
  /** An outbound proxy, where calls and the REGISTER are sent instead of where the URI says. On an update, an empty string clears it; a field left out is kept. */
  proxy?: string;
  /** For the carrier's challenges. On an update, an empty string clears it */
  username?: string;
  /** Written, never returned (`password_set` says whether there is one). On an update, an empty string removes it; a field left out keeps it */
  password?: string;
  register?: {
    enabled?: boolean;
    expires?: number;
    /** The user part of the Contact registered, where the carrier sends calls */
    contact_user?: string;
  };
  /** Addresses or CIDR ranges a call from the trunk comes from */
  inbound_addresses?: Array<string>;
  /** A CA file for TLS to the trunk; empty is the system's store, and on an update an empty string clears it */
  tls_ca?: string;
  /** Accept the carrier's RSA certificate, which is otherwise refused; warned of at startup, at each connection and by --check. False by default. */
  tls_allow_rsa?: boolean;
  /** Anything a routing script reads (docs/scripting.md, Trunks without writing Lua). The node itself reads `focus` for its API views (the rooms a client may dial) and nothing else; `dtmf`, `media_profile`, `codes`, `numbers` and the rest are the standard scripts'. */
  attributes?: Record<string, unknown>;
};

/** A trunk as stored, each field as `TrunkWrite` describes it, without the password. */
export type Trunk = {
  name: string;
  uri: string;
  /** Empty for none */
  proxy: string;
  /** Empty for none */
  username: string;
  /** Whether there is a password, which is never returned */
  password_set: boolean;
  register: {
    enabled: boolean;
    expires: number;
    /** Empty for none */
    contact_user: string;
  };
  inbound_addresses: Array<string>;
  /** Empty for the system's store */
  tls_ca: string;
  tls_allow_rsa: boolean;
  attributes: Record<string, unknown>;
  /** Unix seconds */
  created_at: number;
  /**
   * What the node registering to the trunk last reported; null when the trunk does not
   * register or no node has reported yet.
   */
  registration: {
    /** The trunk's name */
    trunk: string;
    node: string;
    state: 'registering' | 'registered' | 'failed';
    /** The carrier's response line for registered, the reason for failed, empty while registering */
    detail: string;
    /** When the registration lapses, Unix seconds; 0 while not registered */
    expires_at: number;
    /** When the node reported it, ISO 8601 UTC */
    at: string;
  } | null;
};

/**
 * A conference focus (RFC 4579), of one of two kinds. `trunk`: a trunk whose
 * `attributes.focus` names a `prefix`, shown as `Trunk` with that prefix and the realms it
 * serves beside the trunk's fields, and made, changed and removed as a trunk. `local`: a
 * realm whose `attributes.conference.prefix` is set, so this node is the focus of its rooms
 * (docs/design/conferencing.md, "The node is the focus"), named by the realm, which is the
 * one realm it serves; it has none of the trunk's fields, and is made, changed and removed
 * as the realm's attributes.
 */
export type Focus = {
  kind: 'local' | 'trunk';
  /** The trunk's name, or for `local` the realm's */
  name: string;
  uri?: string;
  /** Empty for none */
  proxy?: string;
  /** Empty for none */
  username?: string;
  /** Whether there is a password, which is never returned */
  password_set?: boolean;
  register?: {
    enabled: boolean;
    expires: number;
    /** Empty for none */
    contact_user: string;
  };
  inbound_addresses?: Array<string>;
  /** Empty for the system's store */
  tls_ca?: string;
  tls_allow_rsa?: boolean;
  attributes?: Record<string, unknown>;
  /** Unix seconds */
  created_at?: number;
  /**
   * What the node registering to the trunk last reported; null when the trunk does not
   * register or no node has reported yet.
   */
  registration?: {
    /** The trunk's name */
    trunk: string;
    node: string;
    state: 'registering' | 'registered' | 'failed';
    /** The carrier's response line for registered, the reason for failed, empty while registering */
    detail: string;
    /** When the registration lapses, Unix seconds; 0 while not registered */
    expires_at: number;
    /** When the node reported it, ISO 8601 UTC */
    at: string;
  } | null;
  /** What a room's user part starts with, `attributes.focus.prefix`, or for `local` the realm's `attributes.conference.prefix` */
  prefix: string;
  /** The realms whose rooms it serves, `attributes.focus.realms`, empty for every realm; for `local` the realm alone */
  realms: Array<string>;
};

/**
 * A user administers this node. It is not a subscriber: a subscriber belongs to a
 * realm, makes and receives calls and authenticates with Digest. Neither credential
 * works as the other.
 */
export type User = {
  /** As it was given, not the case-folded key it is filed under */
  username: string;
  display_name: string;
  roles: Array<Role>;
  /** A disabled user cannot log in and holds no sessions */
  disabled: boolean;
  /** Unix seconds */
  created_at: number;
  /** Unix seconds, `0` for a user that has never logged in */
  last_login_at: number;
};

export type UserCreate = {
  username: string;
  password: string;
  display_name?: string;
  /** Absent means none; such a user may log in and do nothing */
  roles?: Array<Role>;
};

/**
 * Every field is optional and one that is not given is left alone. `roles` given as
 * `[]` takes them all away.
 */
export type UserUpdate = {
  display_name?: string;
  roles?: Array<Role>;
  disabled?: boolean;
};

export type PasswordChange = {
  password: string;
  /**
   * Required when changing your own password without holding
   * `manage-admin-users`. Ignored when you hold it.
   */
  old_password?: string;
};

/**
 * One shape for every failure. `code` is stable and is what a client branches on;
 * `message` is for a person.
 */
export type Error = {
  error: {
    code: 'invalid_json' | 'invalid_request' | 'unauthorized' | 'forbidden' | 'not_found' | 'method_not_allowed' | 'conflict' | 'datastore_error' | 'internal_error' | 'unavailable' | 'rate_limited' | 'too_many_streams' | 'presence_off' | 'not_answered' | 'policy_not_reloaded' | 'unknown_role' | 'would_lock_out' | 'wrong_password';
    message: string;
  };
};

export type Health = {
  status: 'ok' | 'degraded';
  /** This node's `sip.node_id` */
  node: string;
  version: string;
  /** The datastore driver and its version, as it describes itself */
  datastore: string;
};

export type Node = {
  id: string;
  /** Whether this is the node that answered */
  self: boolean;
  status: 'ok' | 'degraded' | 'stopped' | 'down';
  /** Absent for this node; true when the node's report is more than three status intervals old */
  stale?: boolean;
  version: string;
  /** When the node composed its report; absent for this node */
  at?: string;
  transports: Array<NodeTransport>;
  /**
   * Where a peer node reaches this one's inter-node listener. Absent for this node,
   * for a node that is not in a cluster, and in the list `/subscriber/{realm}/config` gives a
   * client.
   */
  cluster?: {
    address: string;
    port: number;
  };
  /**
   * The routing policy the node last reported on the bus: its driver and, for scripts, a
   * SHA-256 of the scripts it loaded. The nodes of one cluster should agree. Absent for a
   * node that has reported none, and in the list a client is given.
   */
  policy?: {
    driver: string;
    fingerprint?: string;
  };
};

export type NodeTransport = {
  transport: 'udp' | 'tcp' | 'tls' | 'ws' | 'wss';
  address: string;
  port: number;
  /** The SIP URI a client would use for this transport */
  uri: string;
};

export type Realm = {
  /**
   * Anything a routing script reads (docs/scripting.md); the node reads none of it.
   * Settable on create and update, replaced whole when given.
   */
  attributes: Record<string, unknown>;
  name: string;
  id: number;
  /** How long a Digest nonce stays good, in seconds. Default 300. A right answer over an older one is challenged again with stale=true. */
  nonce_expiry: number;
  /** The longest registration this realm grants, in seconds */
  registration_timeout: number;
  /** The most bindings one address of record may hold, 10 by default; a REGISTER that would leave more is refused 403. Zero is no cap. */
  registration_max_bindings: number;
  /** The shortest registration this realm accepts, in seconds. Zero, the default, accepts any. A shorter one is refused with 423 Interval Too Brief carrying this value in Min-Expires (RFC 3261 10.3). */
  registration_minimum: number;
  behaviour: BehaviourSet;
  behaviour_effective: BehaviourEffective;
  behaviour_default: BehaviourEffective;
};

/** What a realm does differently from the server's behaviour section. A setting that is null, or absent, is inherited from the server; null in an update puts a setting back to inheriting. An unknown setting or value is a 400 and changes nothing. */
export type Behaviour = {
  /** Whether this node puts itself in the media path when a media engine is configured. False leaves every session description untouched and the media goes end to end (RFC 3261 16.6), which is right for two endpoints that can reach each other and wrong for anything behind a NAT. */
  media_anchor?: boolean | null;
  /** What the engine is asked to produce for a leg that has not said what it speaks; a leg that has is answered in kind. mirror offers a callee what the caller offered. transport makes ws and wss WebRTC and everything else plain RTP. rtp, webrtc and srtp (RFC 4568 keys in the description) make every leg that. */
  media_profile?: 'mirror' | 'transport' | 'rtp' | 'webrtc' | 'srtp' | null;
  /** How a leg in this realm sends key presses: RFC 4733 telephone-events, SIP INFO or tones in the audio. auto reads it from what the leg offers, and never means INFO. The media engine converts between legs that differ. */
  dtmf?: 'auto' | 'rfc4733' | 'info' | 'inband' | null;
  /** Seconds between OPTIONS to each client registered in this realm, down the flow it registered on; 0 for never, otherwise 5 to 86400. A client that answers with a session description (RFC 3261 11.2) has said what media it takes. */
  qualify_interval?: number | null;
  /** Rewrite the Contact in each request and response this node forwards to the address and port the message came from (Asterisk's rewrite_contact). WebSocket clients are never rewritten. */
  rewrite_contact?: boolean | null;
};

/** What a realm chose, as `Behaviour` describes each; null where it inherits. */
export type BehaviourSet = {
  media_anchor: boolean | null;
  media_profile: 'mirror' | 'transport' | 'rtp' | 'webrtc' | 'srtp' | null;
  dtmf: 'auto' | 'rfc4733' | 'info' | 'inband' | null;
  qualify_interval: number | null;
  rewrite_contact: boolean | null;
};

/** A complete behaviour: in behaviour_effective, what the realm's comes to on the node that answered; in behaviour_default, that node's server default on its own. */
export type BehaviourEffective = {
  media_anchor: boolean;
  media_profile: 'mirror' | 'transport' | 'rtp' | 'webrtc' | 'srtp';
  dtmf: 'auto' | 'rfc4733' | 'info' | 'inband';
  qualify_interval: number;
  rewrite_contact: boolean;
};

export type RealmCreate = {
  /** Anything a routing script reads; replaced whole when given */
  attributes?: Record<string, unknown>;
  name: string;
  /** Generated when it is not given, and never returned */
  nonce_secret?: string;
  nonce_expiry?: number;
  registration_timeout?: number;
  registration_max_bindings?: number;
  registration_minimum?: number;
  behaviour?: Behaviour;
};

export type RealmUpdate = {
  /** Anything a routing script reads; replaced whole when given */
  attributes?: Record<string, unknown>;
  nonce_secret?: string;
  nonce_expiry?: number;
  registration_timeout?: number;
  registration_max_bindings?: number;
  registration_minimum?: number;
  behaviour?: Behaviour;
};

export type CallRecord = {
  /** The Call-ID */
  id: string;
  created_at: string | null;
  /** Null for a call nobody answered */
  answered_at: string | null;
  ended_at: string | null;
  /** Seconds between the answer and the end; zero for a call nobody answered */
  duration: number;
  caller: string | null;
  callee: string | null;
  /** The trunk the call came in by, by name, or null */
  caller_trunk: string | null;
  /** The trunk the call left by, by name, or null */
  callee_trunk: string | null;
  /** The nodes that carried the call, the caller's first */
  nodes: Array<string>;
  /** The engine that anchored the media, null when nothing did. With rtpengine, the engine of the pool that holds the call, as rtpengine://host:port. */
  media_engine: string | null;
};

export type Subscriber = {
  /**
   * Anything a routing script reads (docs/scripting.md); the node reads none of it.
   * Settable on create and update, replaced whole when given.
   */
  attributes: Record<string, unknown>;
  /** Derived from the URI, so every node agrees on it */
  id: number;
  uri: string;
  user: string;
  realm: string;
  behaviour: SubscriberBehaviourSet;
};

export type MediaReoffer = {
  /** The Request-URI the call was for, which is the subscriber's address of record */
  subscriber: string;
  rejected: 'rtp' | 'webrtc';
  /** Null when the other profile was refused as well */
  took: 'rtp' | 'webrtc' | null;
  count: number;
  last_at: string;
  suggested_media_profile: 'rtp' | 'webrtc' | null;
};

/** The behaviour settings that are about an endpoint rather than a realm. Null, or absent, takes the realm's; null in an update goes back to it. Any other setting, or an unknown value, is a 400 and changes nothing. */
export type SubscriberBehaviour = {
  /** What this subscriber's endpoint is, as Asterisk's webrtc=yes says. It decides the first description produced towards the endpoint, above the realm's behaviour and below what the endpoint has itself said in an offer or answer. */
  media_profile?: 'mirror' | 'transport' | 'rtp' | 'webrtc' | 'srtp' | null;
  /** How this subscriber's endpoint sends key presses, above the realm's behaviour: RFC 4733 telephone-events, SIP INFO or tones in the audio. auto reads it from what the endpoint offers. */
  dtmf?: 'auto' | 'rfc4733' | 'info' | 'inband' | null;
};

/** What a subscriber chose, as `SubscriberBehaviour` describes each; null where it takes its realm's. */
export type SubscriberBehaviourSet = {
  media_profile: 'mirror' | 'transport' | 'rtp' | 'webrtc' | 'srtp' | null;
  dtmf: 'auto' | 'rfc4733' | 'info' | 'inband' | null;
};

/** One of `password` or `ha1` is required. */
export type SubscriberCreate = {
  /** Anything a routing script reads; replaced whole when given */
  attributes?: Record<string, unknown>;
  user: string;
  /** Turned into HA1 here and not stored */
  password?: string;
  /** For importing a subscriber that already has one */
  ha1?: string;
  behaviour?: SubscriberBehaviour;
};

/** Any of `password` or `ha1`, and `behaviour`. */
export type SubscriberUpdate = {
  /** Anything a routing script reads; replaced whole when given */
  attributes?: Record<string, unknown>;
  password?: string;
  ha1?: string;
  behaviour?: SubscriberBehaviour;
};

export type Ban = {
  /** The banned address */
  source: string;
  /** The node that banned it */
  node: string;
  /** When this node began to hold it */
  since: string;
  until: string;
  seconds_left: number;
};

export type ClosedAor = {
  /** The address of record, as sip:user@host */
  aor: string;
  node: string;
  since: string;
  until: string;
  seconds_left: number;
};

/** A room with somebody in it, as the call records say: every live call whose callee is the room's focus (RFC 4579, docs/design/conferencing.md), wherever in the cluster it is carried. */
export type Conference = {
  /** The conference URI as dialled */
  uri: string;
  /** The trunk that is the room's focus, once it has answered a call */
  focus: string | null;
  participants: Array<{
    call: string;
    identity: string;
    subscriber: string | null;
    state: 'Initial' | 'Trying' | 'Ringing' | 'Connected' | 'Closing';
    joined_at: string;
    node: string;
  }>;
};

export type Call = {
  /** The Call-ID */
  id: string;
  /** The conference URI this call is a leg of, when its callee is a room's focus (RFC 4579); null for a call between two. */
  focus: string | null;
  state: 'Initial' | 'Trying' | 'Ringing' | 'Connected' | 'Closing' | 'Closed';
  created_at: string | null;
  answered_at: string | null;
  participants: Array<CallParticipant>;
  media: CallMedia;
};

export type CallParticipant = {
  /** The participant's SIP URI */
  identity: string;
  originator: boolean;
  /** What the leg's own session description said it is, null until it has said */
  profile: 'webrtc' | 'plain-rtp' | 'srtp-sdes' | null;
  /** How the leg sends key presses, null until the node has decided */
  dtmf: 'auto' | 'rfc4733' | 'info' | 'inband' | null;
  /** The trunk this leg runs over, by name - the one the call came in by or left by - or null */
  trunk: string | null;
};

/** Null for a call nothing anchors */
export type CallMedia = {
  engine: string;
  /** How long all of the call's media has been silent */
  idle_seconds: number | null;
  legs: Array<CallLeg>;
} | null;

export type CallLeg = {
  /** Always null; see listCalls */
  participant: number | null;
  packets_in?: number;
  bytes_in?: number;
  packets_out?: number;
  bytes_out?: number;
};

export type MediaEngine = {
  engine: string | null;
  connected: boolean;
  capabilities: Array<'bridge' | 'conference' | 'record' | 'transcode' | 'dtmf'>;
};

export type Registration = {
  /** The subscriber's URI */
  subscriber: string;
  subscriber_id: number;
  contact: string;
  registered_at: number;
  expires_at: number;
  /** The contact is on a private address, so replies go back down the flow */
  nat: boolean;
  /** Which node holds the flow. Empty on a single node */
  node_id: string;
  /** The connection it was learned over (RFC 5626). Empty on a single node */
  flow_id: string;
  /** The RFC 3327 Path recorded at registration */
  path: string;
};

export type PresenceSubscription = {
  /** The subscription's identifier */
  id: string;
  /** Who is watching, as the SUBSCRIBE's From named them */
  watcher: string;
  /** Whom they watch, an address of record */
  presentity: string;
  package: 'presence' | 'dialog';
  /** The node that holds the watcher's subscription and sends its NOTIFYs */
  node_id: string;
  expires_at: number;
};

export type Presence = {
  /** The address of record */
  subscriber: string;
  /** Open when any tuple is (RFC 3863 4.1.4) */
  basic: 'open' | 'closed';
  /** Whether the state is what was published, or whether it has a registration */
  source: 'published' | 'registrations';
  /** The PIDF document a `presence` watcher is sent */
  document: string;
  publications: Array<{
    /** The entity tag the publisher refreshes it by (RFC 3903 SIP-ETag) */
    etag: string;
    content_type: string;
    expires_at: number;
    /** As published */
    document: string;
  }>;
  /** Its calls now, from its own side */
  dialogs: Array<{
    id: string;
    call_id: string;
    state: 'trying' | 'early' | 'confirmed' | 'terminated';
    direction: 'initiator' | 'recipient';
    local: string;
    remote: string;
  }>;
};

export const operations = {
  /** Whether this node is serving */
  getHealth: (): ApiRequest<Health> => ({ method: 'GET', path: `/health` }),
  /** Exchange a username and password for a session token */
  login: (body: LoginRequest): ApiRequest<LoginResponse> => ({ method: 'POST', path: `/auth/login`, body }),
  /** End the presented session */
  logout: (): ApiRequest<void> => ({ method: 'POST', path: `/auth/logout` }),
  /** Who this credential is and what roles it holds */
  getSession: (): ApiRequest<Session> => ({ method: 'GET', path: `/session` }),
  /** The cluster as this node knows it */
  listNodes: (): ApiRequest<Array<Node>> => ({ method: 'GET', path: `/nodes` }),
  /** The event bus, as Server-Sent Events */
  streamEvents: (): ApiRequest<string> => ({ method: 'GET', path: `/events` }),
  /** What a subscriber's softphone needs that it cannot be told by hand */
  getSubscriberConfig: (realm: string): ApiRequest<ClientConfig> => ({ method: 'GET', path: `/subscriber/${segment(realm)}/config` }),
  /** The subscriber's own bindings */
  listOwnRegistrations: (realm: string): ApiRequest<Array<Registration>> => ({ method: 'GET', path: `/subscriber/${segment(realm)}/registrations` }),
  /** Change the subscriber's own password */
  changeOwnPassword: (realm: string, body: {
    password: string;
  }): ApiRequest<void> => ({ method: 'PUT', path: `/subscriber/${segment(realm)}/password`, body }),
  /** Every realm this node serves */
  listRealms: (): ApiRequest<Array<Realm>> => ({ method: 'GET', path: `/realms` }),
  /** Create a realm */
  createRealm: (body: RealmCreate): ApiRequest<Realm> => ({ method: 'POST', path: `/realms`, body }),
  /** One realm */
  getRealm: (realm: string): ApiRequest<Realm> => ({ method: 'GET', path: `/realms/${segment(realm)}` }),
  /** Update a realm */
  updateRealm: (realm: string, body: RealmUpdate): ApiRequest<Realm> => ({ method: 'PUT', path: `/realms/${segment(realm)}`, body }),
  /** Delete a realm */
  deleteRealm: (realm: string): ApiRequest<void> => ({ method: 'DELETE', path: `/realms/${segment(realm)}` }),
  /** Every subscriber in a realm */
  listSubscribers: (realm: string): ApiRequest<Array<Subscriber>> => ({ method: 'GET', path: `/realms/${segment(realm)}/subscribers` }),
  /** Create a subscriber */
  createSubscriber: (realm: string, body: SubscriberCreate): ApiRequest<Subscriber> => ({ method: 'POST', path: `/realms/${segment(realm)}/subscribers`, body }),
  /** One subscriber */
  getSubscriber: (realm: string, user: string): ApiRequest<Subscriber> => ({ method: 'GET', path: `/realms/${segment(realm)}/subscribers/${segment(user)}` }),
  /** Change a subscriber's credential */
  updateSubscriber: (realm: string, user: string, body: SubscriberUpdate): ApiRequest<Subscriber> => ({ method: 'PUT', path: `/realms/${segment(realm)}/subscribers/${segment(user)}`, body }),
  /** Delete a subscriber */
  deleteSubscriber: (realm: string, user: string): ApiRequest<void> => ({ method: 'DELETE', path: `/realms/${segment(realm)}/subscribers/${segment(user)}` }),
  /** A subscriber's presence, as its watchers are told it */
  getSubscriberPresence: (realm: string, user: string): ApiRequest<Presence> => ({ method: 'GET', path: `/realms/${segment(realm)}/subscribers/${segment(user)}/presence` }),
  /** Who is watching whom, across the cluster */
  listPresenceSubscriptions: (): ApiRequest<Array<PresenceSubscription>> => ({ method: 'GET', path: `/presence/subscriptions` }),
  /** Where subscribers are currently reachable */
  listRegistrations: (query: { realm?: string } = {}): ApiRequest<Array<Registration>> => ({ method: 'GET', path: `/registrations${search(query)}` }),
  /** The rooms with somebody in them */
  listConferences: (): ApiRequest<Array<Conference>> => ({ method: 'GET', path: `/conferences` }),
  /** One room */
  getConference: (uri: string): ApiRequest<Conference> => ({ method: 'GET', path: `/conferences/${segment(uri)}` }),
  /** Remove a participant */
  leaveConference: (uri: string, call: string): ApiRequest<{
    id: string;
    conference: string;
  }> => ({ method: 'DELETE', path: `/conferences/${segment(uri)}/calls/${segment(call)}` }),
  /** The calls this node is carrying now */
  listCalls: (): ApiRequest<Array<Call>> => ({ method: 'GET', path: `/calls` }),
  /** The calls that have ended */
  listCallRecords: (query: { limit?: number } = {}): ApiRequest<Array<CallRecord>> => ({ method: 'GET', path: `/call-records${search(query)}` }),
  /** One live call */
  getCall: (call: string): ApiRequest<Call> => ({ method: 'GET', path: `/calls/${segment(call)}` }),
  /** End a call */
  hangUpCall: (call: string): ApiRequest<{
    id: string;
  }> => ({ method: 'DELETE', path: `/calls/${segment(call)}` }),
  /** Every trunk */
  listTrunks: (): ApiRequest<Array<Trunk>> => ({ method: 'GET', path: `/trunks` }),
  /** Add a trunk */
  createTrunk: (body: TrunkWrite): ApiRequest<Trunk> => ({ method: 'POST', path: `/trunks`, body }),
  /** One trunk */
  getTrunk: (trunk: string): ApiRequest<Trunk> => ({ method: 'GET', path: `/trunks/${segment(trunk)}` }),
  /** Change a trunk */
  updateTrunk: (trunk: string, body: TrunkWrite): ApiRequest<Trunk> => ({ method: 'PUT', path: `/trunks/${segment(trunk)}`, body }),
  /** Remove a trunk */
  deleteTrunk: (trunk: string): ApiRequest<void> => ({ method: 'DELETE', path: `/trunks/${segment(trunk)}` }),
  /** The conference focuses, trunks and this node's own */
  listFocuses: (): ApiRequest<Array<Focus>> => ({ method: 'GET', path: `/focuses` }),
  /** One focus */
  getFocus: (trunk: string): ApiRequest<Focus> => ({ method: 'GET', path: `/focuses/${segment(trunk)}` }),
  /** Read the routing scripts again */
  reloadPolicy: (): ApiRequest<{
    driver: string;
    /** SHA-256 of the scripts loaded, absent for builtin:// */
    fingerprint?: string;
  }> => ({ method: 'POST', path: `/policy/reload` }),
  /** The media engine and what it can do */
  getMediaEngine: (): ApiRequest<MediaEngine> => ({ method: 'GET', path: `/media` }),
  /** Subscribers that refused the media profile they were offered */
  listMediaReoffers: (): ApiRequest<Array<MediaReoffer>> => ({ method: 'GET', path: `/media/reoffers` }),
  /** The addresses banned for guessing passwords over SIP */
  listBans: (): ApiRequest<Array<Ban>> => ({ method: 'GET', path: `/security/bans` }),
  /** Lift a ban */
  liftBan: (source: string): ApiRequest<{
    source: string;
  }> => ({ method: 'DELETE', path: `/security/bans/${segment(source)}` }),
  /** The addresses of record closed to strangers for guessing */
  listClosedAors: (): ApiRequest<Array<ClosedAor>> => ({ method: 'GET', path: `/security/closed-aors` }),
  /** Reopen an address of record */
  reopenAor: (aor: string): ApiRequest<{
    aor: string;
  }> => ({ method: 'DELETE', path: `/security/closed-aors/${segment(aor)}` }),
  /** Registered clients this node is probing with OPTIONS */
  listQualifiedClients: (): ApiRequest<Array<{
    subscriber: string;
    contact: string | null;
    interval: number;
    answered_at: string | null;
    unanswered: number;
    said_media_profile: 'rtp' | 'webrtc' | 'srtp' | null;
  }>> => ({ method: 'GET', path: `/qualify` }),
  /** Every user that can administer this node */
  listUsers: (): ApiRequest<Array<User>> => ({ method: 'GET', path: `/users` }),
  /** Create a user */
  createUser: (body: UserCreate): ApiRequest<User> => ({ method: 'POST', path: `/users`, body }),
  /** One user */
  getUser: (user: string): ApiRequest<User> => ({ method: 'GET', path: `/users/${segment(user)}` }),
  /** Change a user */
  updateUser: (user: string, body: UserUpdate): ApiRequest<User> => ({ method: 'PUT', path: `/users/${segment(user)}`, body }),
  /** Delete a user */
  deleteUser: (user: string): ApiRequest<void> => ({ method: 'DELETE', path: `/users/${segment(user)}` }),
  /** Set a password */
  setPassword: (user: string, body: PasswordChange): ApiRequest<void> => ({ method: 'POST', path: `/users/${segment(user)}/password`, body }),
  /** Sign a user out everywhere */
  revokeSessions: (user: string): ApiRequest<void> => ({ method: 'DELETE', path: `/users/${segment(user)}/sessions` }),
};
