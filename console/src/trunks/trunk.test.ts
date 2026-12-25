import { describe, expect, it } from 'vitest';
import type { Trunk } from '../api/types';
import { attributesText, parseAttributes } from '../components/attributes';
import { createTrunk, describeRegistration, trunkChanges, trunkForm, trunkProblem } from './trunk';

const ACME: Trunk = {
  name: 'acme',
  uri: 'sip:sip.acme.example;transport=tls',
  proxy: 'sip:203.0.113.10:5060',
  username: '4420',
  password_set: true,
  register: { enabled: true, expires: 300, contact_user: '' },
  inbound_addresses: ['203.0.113.0/24'],
  tls_ca: '',
  tls_allow_rsa: false,
  attributes: { prefixes: ['+44'], priority: 100 },
  created_at: 1_700_000_000,
  registration: null,
};

describe('parseAttributes', () => {
  it('reads an object, and nothing at all as no attributes', () => {
    expect(parseAttributes('{"prefixes": ["+44"]}')).toEqual({ value: { prefixes: ['+44'] } });
    expect(parseAttributes('  ')).toEqual({ value: {} });
  });

  it('refuses what is not an object, which the node would refuse too', () => {
    for (const text of ['[1]', 'null', '"text"', '3', '{prefixes: 1}']) expect(parseAttributes(text)).toHaveProperty('problem');
  });

  it('reads back what it shows', () => {
    expect(parseAttributes(attributesText(ACME.attributes))).toEqual({ value: ACME.attributes });
  });
});

describe('trunkChanges', () => {
  it('sends nothing for a form nobody touched', () => {
    expect(trunkChanges(ACME, trunkForm(ACME))).toEqual({});
  });

  it('sends only what changed, so another administrator\'s change to the rest stands', () => {
    expect(trunkChanges(ACME, { ...trunkForm(ACME), uri: 'sip:new.example' })).toEqual({ uri: 'sip:new.example' });
    expect(trunkChanges(ACME, { ...trunkForm(ACME), expires: '600' })).toEqual({ register: { expires: 600 } });
    expect(trunkChanges(ACME, { ...trunkForm(ACME), allowRsa: true })).toEqual({ tls_allow_rsa: true });
  });

  it('clears a text with an empty string, since a field left out is kept', () => {
    expect(trunkChanges(ACME, { ...trunkForm(ACME), proxy: ' ' })).toEqual({ proxy: '' });
  });

  it('keeps the password when none is typed, and removes it only when asked', () => {
    expect(trunkChanges(ACME, { ...trunkForm(ACME), password: 'fresh' })).toEqual({ password: 'fresh' });
    expect(trunkChanges(ACME, { ...trunkForm(ACME), removePassword: true })).toEqual({ password: '' });
  });

  it('sends the attributes and the inbound addresses whole, as the node replaces them', () => {
    expect(trunkChanges(ACME, { ...trunkForm(ACME), attributes: '{"prefixes": ["+44"]}' })).toEqual({ attributes: { prefixes: ['+44'] } });
    expect(trunkChanges(ACME, { ...trunkForm(ACME), inbound: '203.0.113.0/24\n\n 2001:db8::1 ' }))
      .toEqual({ inbound_addresses: ['203.0.113.0/24', '2001:db8::1'] });
  });
});

describe('createTrunk', () => {
  it('leaves out what was not given', () => {
    expect(createTrunk({ ...trunkForm(), name: ' pbx ', uri: 'sip:pbx.example' })).toEqual({ name: 'pbx', uri: 'sip:pbx.example' });
  });
});

describe('trunkProblem', () => {
  const good = { ...trunkForm(), name: 'pbx', uri: 'sip:pbx.example' };

  it('takes a name and a URI as enough', () => {
    expect(trunkProblem(good)).toBeUndefined();
  });

  it('says what the node would refuse', () => {
    expect(trunkProblem({ ...good, name: 'two words' })).toMatch(/name/);
    expect(trunkProblem({ ...good, name: 'x'.repeat(65) })).toMatch(/name/);
    expect(trunkProblem({ ...good, register: true })).toMatch(/username or a contact user/);
    expect(trunkProblem({ ...good, register: true, contactUser: 'me' })).toBeUndefined();
    expect(trunkProblem({ ...good, expires: '59' })).toMatch(/60 to 86400/);
    expect(trunkProblem({ ...good, expires: '1.5e3' })).toMatch(/60 to 86400/);
    expect(trunkProblem({ ...good, attributes: '[]' })).toMatch(/object/);
  });
});

describe('describeRegistration', () => {
  const reported = (state: 'registering' | 'registered' | 'failed', expires_at: number): Trunk => ({
    ...ACME, registration: { trunk: ACME.name, node: 'node-a', state, detail: '', expires_at, at: '2026-12-25T00:00:00Z' },
  });

  it('tells a trunk that does not register from one no node has reported on', () => {
    expect(describeRegistration({ ...ACME, register: { ...ACME.register, enabled: false } }, 1000)).toEqual({ label: 'Does not register' });
    expect(describeRegistration(ACME, 1000).tone).toBe('warn');
  });

  it('does not call a registration that has lapsed registered', () => {
    expect(describeRegistration(reported('registered', 1200), 1000)).toEqual({ label: 'Registered', tone: 'ok' });
    expect(describeRegistration(reported('registered', 900), 1000).tone).toBe('down');
    expect(describeRegistration(reported('registering', 0), 1000).tone).toBe('warn');
    expect(describeRegistration(reported('failed', 0), 1000).tone).toBe('down');
  });
});
