import type { CreateTrunk, Trunk, UpdateTrunk } from '../api/types';
import { TRUNK_EXPIRES_MAX, TRUNK_EXPIRES_MIN, TRUNK_NAME } from '../api/types';
import { attributesText, parseAttributes } from './attributes';

/** A trunk as edited: every field as the text or the tick it is entered as. */
export interface TrunkForm {
  name: string;
  uri: string;
  proxy: string;
  username: string;
  /** Only ever a new one: the node does not return the one it holds. */
  password: string;
  removePassword: boolean;
  register: boolean;
  expires: string;
  contactUser: string;
  /** One address or range to a line. */
  inbound: string;
  tlsCa: string;
  allowRsa: boolean;
  attributes: string;
}

/** What the node makes of a trunk given nothing but a name and a URI. */
const DEFAULTS: Trunk = {
  name: '',
  uri: '',
  proxy: '',
  username: '',
  password_set: false,
  register: { enabled: false, expires: 300, contact_user: '' },
  inbound_addresses: [],
  tls_ca: '',
  tls_allow_rsa: false,
  attributes: {},
  created_at: 0,
  registration: null,
};

export function trunkForm(trunk: Trunk = DEFAULTS): TrunkForm {
  return {
    name: trunk.name,
    uri: trunk.uri,
    proxy: trunk.proxy,
    username: trunk.username,
    password: '',
    removePassword: false,
    register: trunk.register.enabled,
    expires: String(trunk.register.expires),
    contactUser: trunk.register.contact_user,
    inbound: trunk.inbound_addresses.join('\n'),
    tlsCa: trunk.tls_ca,
    allowRsa: trunk.tls_allow_rsa,
    attributes: attributesText(trunk.attributes),
  };
}

/** Why the node would refuse the form as it stands, or `undefined`. What only the node can judge is left to it. */
export function trunkProblem(form: TrunkForm): string | undefined {
  if (!TRUNK_NAME.test(form.name.trim())) return 'A name is 1 to 64 letters, digits, dots, hyphens and underscores.';
  if (!form.uri.trim()) return 'A SIP URI is needed.';
  if (form.register && !form.username.trim() && !form.contactUser.trim()) {
    return 'A trunk that registers needs a username or a contact user to register as.';
  }
  const expires = Number(form.expires);
  if (!/^\d+$/.test(form.expires.trim()) || expires < TRUNK_EXPIRES_MIN || expires > TRUNK_EXPIRES_MAX) {
    return `A registration lasts ${TRUNK_EXPIRES_MIN} to ${TRUNK_EXPIRES_MAX} seconds.`;
  }
  const attributes = parseAttributes(form.attributes);
  return 'problem' in attributes ? attributes.problem : undefined;
}

/**
 * Only what the form changes. The node keeps a field left out, so a change
 * somebody else made to the rest meanwhile stands. An empty string clears.
 */
export function trunkChanges(trunk: Trunk, form: TrunkForm): UpdateTrunk {
  const changes: UpdateTrunk = {};
  const text = (field: 'uri' | 'proxy' | 'username' | 'tls_ca', entered: string) => {
    if (entered.trim() !== trunk[field]) changes[field] = entered.trim();
  };
  text('uri', form.uri);
  text('proxy', form.proxy);
  text('username', form.username);
  text('tls_ca', form.tlsCa);
  if (form.removePassword) changes.password = '';
  else if (form.password) changes.password = form.password;

  const register: UpdateTrunk['register'] = {};
  if (form.register !== trunk.register.enabled) register.enabled = form.register;
  if (Number(form.expires) !== trunk.register.expires) register.expires = Number(form.expires);
  if (form.contactUser.trim() !== trunk.register.contact_user) register.contact_user = form.contactUser.trim();
  if (Object.keys(register).length > 0) changes.register = register;

  const inbound = form.inbound.split('\n').map((line) => line.trim()).filter(Boolean);
  if (inbound.join('\n') !== trunk.inbound_addresses.join('\n')) changes.inbound_addresses = inbound;
  if (form.allowRsa !== trunk.tls_allow_rsa) changes.tls_allow_rsa = form.allowRsa;

  const attributes = parseAttributes(form.attributes);
  if ('value' in attributes && JSON.stringify(attributes.value) !== JSON.stringify(trunk.attributes)) {
    changes.attributes = attributes.value;
  }
  return changes;
}

export function createTrunk(form: TrunkForm): CreateTrunk {
  return { ...trunkChanges(DEFAULTS, form), name: form.name.trim(), uri: form.uri.trim() };
}

/** Whether a trunk is registered, in words, and how bad that is. */
export function describeRegistration(trunk: Trunk, nowSeconds: number): { label: string; tone?: 'ok' | 'warn' | 'down' } {
  if (!trunk.register.enabled) return { label: 'Does not register' };
  if (!trunk.registration) return { label: 'Not reported yet', tone: 'warn' };
  const { state, expires_at } = trunk.registration;
  if (state === 'registering') return { label: 'Registering', tone: 'warn' };
  if (state === 'failed') return { label: 'Registration failed', tone: 'down' };
  // The node that held it may have gone before it could say so.
  return expires_at > nowSeconds ? { label: 'Registered', tone: 'ok' } : { label: 'Registration lapsed', tone: 'down' };
}
