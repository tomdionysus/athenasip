/**
 * The admin API's records by the names the console uses, over the types
 * `generated.ts` takes from the server's `docs/api/openapi.yaml`, where each
 * field is described. By hand here is what that document does not say: what an
 * older node leaves out, and the limits a form checks.
 *
 * Ids are 64-bit on the server and arrive rounded in a JavaScript number, so
 * never key on one: a realm is keyed by its name, a subscriber by its user.
 */
import type * as api from './generated';

/** An answer whose fields `K` a node older than them does not send. */
type Since<T, K extends keyof T> = Omit<T, K> & Partial<Pick<T, K>>;

export type SipTransport = NodeTransport['transport'];

/**
 * What a user may do, from the server's `docs/authentication.md`. Roles are
 * independent permissions, not ranks: a user holds exactly those given,
 * possibly none.
 */
export type Role = api.Role;

export const ROLES: readonly Role[] = [
  'view-cluster-status',
  'manage-realms',
  'manage-realm-subscribers',
  'manage-admin-users',
  'manage-cluster',
  'manage-trunks',
];

/** `GET /session`: who the presented session token is, and what it may do. */
export type SessionInfo = Since<Omit<api.Session, 'kind'>, 'expires_at'>;

export type LoginResult = api.LoginResponse;

/** A console user: a person or system that administers the node. Not a realm subscriber. */
export type AdminUser = api.User;
export type CreateAdminUser = Required<api.UserCreate>;
/** Only the fields given are changed. */
export type UpdateAdminUser = api.UserUpdate;
/** `old_password` is required to change your own, and not needed with `manage-admin-users`. */
export type ChangePassword = api.PasswordChange;

/** What routing scripts read off a record. The node keeps it and reads none of it. */
export type Attributes = Record<string, unknown>;

/** What a trunk may be called. Matched without regard to case. */
export const TRUNK_NAME = /^[A-Za-z0-9._-]{1,64}$/;
/** The seconds a trunk's registration may ask for. */
export const TRUNK_EXPIRES_MIN = 60;
export const TRUNK_EXPIRES_MAX = 86_400;

/** A connection to a carrier or another PBX. An empty string is a setting not made. */
export type Trunk = api.Trunk;
export type TrunkRegister = Trunk['register'];
/** What the node that registers to a trunk last said of it. */
export type TrunkRegistration = NonNullable<Trunk['registration']>;

/** Only the fields given are changed. `inbound_addresses` and `attributes` are replaced whole; an empty string clears. */
export type UpdateTrunk = Omit<api.TrunkWrite, 'name'>;
export type CreateTrunk = UpdateTrunk & { name: string; uri: string };

/** `GET /health`. Open, with no token. `degraded` comes with a 503. */
export type Health = api.Health;

export type NodeTransport = api.NodeTransport;

/** A subscriber's own credentials, which sign the routes under `/subscriber/{realm}/`. Held in memory only. */
export interface SubscriberLine {
  realm: string;
  user: string;
  password: string;
}

/** `GET /subscriber/{realm}/config`: what a subscriber's browser needs to register and place a call. */
export type ClientConfig = Since<api.ClientConfig, 'websocket_uris' | 'nodes' | 'realm'>;
/** One of its `ice_servers`, shaped as `RTCIceServer`. The `username` is a credential's expiry, not an identity. */
export type IceServer = ClientConfig['ice_servers'][number];
/** What a realm expects of a client. */
export type RealmClientPolicy = api.ClientConfig['realm'];

/**
 * `GET /nodes`: this node first, marked `self`, then every other node as it
 * last described itself on the event bus.
 */
export type ClusterNode = Since<api.Node, 'status' | 'version'>;
/** The routing policy a node runs; absent for a node that has reported none. */
export type NodePolicy = NonNullable<ClusterNode['policy']>;

/** What the media engine is asked to produce for a leg that has not said what it speaks. */
export type MediaProfile = BehaviourEffective['media_profile'];

export const MEDIA_PROFILES: readonly MediaProfile[] = ['mirror', 'transport', 'rtp', 'webrtc', 'srtp'];

/** How a leg sends key presses. */
export type DtmfMethod = NonNullable<BehaviourEffective['dtmf']>;

export const DTMF_METHODS: readonly DtmfMethod[] = ['auto', 'rfc4733', 'info', 'inband'];

/**
 * A realm's overrides of the server's `behaviour:` section. Null inherits the
 * server's; in an update, null goes back to inheriting and a setting left out
 * is left alone.
 */
export type Behaviour = api.Behaviour;

/** A complete behaviour: what a realm's comes to, or the server's own. */
export type BehaviourEffective = Since<api.BehaviourEffective, 'dtmf'>;

/** The bounds the node puts on `qualify_interval` other than 0. */
export const QUALIFY_MIN = 5;
export const QUALIFY_MAX = 86400;

/** A SIP domain this server is responsible for. Addressed by `name`. */
export type Realm = Omit<Since<api.Realm, 'attributes' | 'registration_max_bindings'>, 'behaviour' | 'behaviour_effective' | 'behaviour_default'> & {
  /** As the realm set it: every setting present, null where it inherits. */
  behaviour: Since<api.BehaviourSet, 'dtmf'>;
  behaviour_effective: BehaviourEffective;
  /** The `behaviour:` section of the node that answered: what a null setting inherits. */
  behaviour_default: BehaviourEffective;
};

/** Only the fields given are changed, and `attributes` is replaced whole. A realm cannot be renamed. */
export type RealmSettings = Omit<api.RealmUpdate, 'nonce_secret'>;
export type UpdateRealm = RealmSettings;
/** The server generates `nonce_secret` and never returns it. */
export type CreateRealm = RealmSettings & { name: string };

/** One subscriber in one realm. Addressed by `user` within its realm. */
export type Subscriber = Omit<Since<api.Subscriber, 'attributes'>, 'behaviour'> & {
  /** As the subscriber set it: null where it takes its realm's. */
  behaviour: Since<api.SubscriberBehaviourSet, 'dtmf'>;
};

/**
 * The behaviour settings that belong to an endpoint. Each overrides the
 * realm's and yields to what the endpoint has itself said. Null takes the
 * realm's; null in an update goes back to it.
 */
export type SubscriberBehaviour = api.SubscriberBehaviour;

/** Only the fields given are changed. `attributes` is replaced whole. */
export type UpdateSubscriber = Omit<api.SubscriberUpdate, 'ha1'>;
/** The server computes HA1 from the password and keeps only that. */
export type CreateSubscriber = UpdateSubscriber & { user: string; password: string };

/** A live binding. Read only: only a REGISTER writes one. */
export type Registration = api.Registration;

/** A subscriber's state as its watchers are told it. */
export type Presence = api.Presence;
/** One of a subscriber's calls, from its own side (RFC 4235). */
export type PresenceDialog = Presence['dialogs'][number];
/** A phone's subscription to somebody's presence or calls. Read only: only a SUBSCRIBE makes one. */
export type PresenceSubscription = api.PresenceSubscription;

/** Whether a transport carries signalling in the clear. */
export function isEncrypted(transport: SipTransport): boolean {
  return transport === 'tls' || transport === 'wss';
}

/** One party to a call, as its own signalling described it. */
export type CallParticipant = Since<api.CallParticipant, 'trunk' | 'dtmf'>;

/**
 * One end of one stream as the media engine sees it, cumulative over the
 * call. `_in` arrived from that end, `_out` was sent to it. A direction the
 * engine does not report is absent, never zero.
 */
export type CallLeg = api.CallLeg;
export type CallMedia = NonNullable<api.CallMedia>;

/** `GET /call-records`: one call that has ended. A call refused before anything rang has none. */
export type CallRecord = Since<api.CallRecord, 'caller_trunk' | 'callee_trunk'>;

/** `GET /calls`: one live call. An ended call is gone from the list. */
export type Call = Omit<Since<api.Call, 'focus'>, 'participants'> & { participants: CallParticipant[] };
/** As the server's `Call::state_to_string` spells it. */
export type CallState = Call['state'];

/** `GET /media`: the engine's name and what it can do, never its URL. */
export type MediaEngine = api.MediaEngine;

/** `GET /media/reoffers`: a subscriber whose endpoint refused an offer and was offered the other profile once. */
export type MediaReoffer = api.MediaReoffer;

/** `GET /qualify`: a registered client this node probes with OPTIONS, down the flow it registered on. */
export type QualifiedClient = NonNullable<ReturnType<typeof api.operations.listQualifiedClients>['answer']>[number];
