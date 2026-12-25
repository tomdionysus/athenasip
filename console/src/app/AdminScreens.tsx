import { Suspense, lazy, useState, type ReactNode } from 'react';
import { Navigate, Route, Routes, useLocation } from 'react-router-dom';
import type { AdminApi } from '../api/AdminApi';
import type { Role, SessionInfo } from '../api/types';
import { NoPermissionsScreen } from '../auth/NoPermissionsScreen';
import { ROLE_TEXT, can } from '../auth/roles';
import { Loading } from '../components/Status';
import { LiveProvider } from '../live/LiveProvider';
import { CallsScreen } from '../screens/CallsScreen';
import { DiagnosticsScreen } from '../screens/DiagnosticsScreen';
import { MediaScreen } from '../screens/MediaScreen';
import { NotFoundScreen } from '../screens/NotFoundScreen';
import { OverviewScreen } from '../screens/OverviewScreen';
import { PresenceScreen } from '../screens/PresenceScreen';
import { RealmsScreen } from '../screens/RealmsScreen';
import { RegistrationsScreen } from '../screens/RegistrationsScreen';
import { SecurityScreen, TlsScreen } from '../screens/SecurityScreen';
import { SettingsScreen } from '../screens/SettingsScreen';
import { SubscribersScreen } from '../screens/SubscribersScreen';
import { TrunksScreen } from '../screens/TrunksScreen';
import { UsersScreen } from '../screens/UsersScreen';
import { pageOptions } from '../softphone/page';
import { routes } from './routes';

/** Loaded on demand: it pulls in JsSIP, which is most of the bundle. */
const SoftphoneScreen = lazy(async () => ({ default: (await import('../screens/SoftphoneScreen')).SoftphoneScreen }));

/** Loaded on demand for the same reason. */
const PhoneHost = lazy(() => import('../phone/PhoneHost'));

/** Renders `children` if any of `roles` is held, and otherwise says which role is needed. */
function Require({ roles, held, children }: { roles: readonly Role[]; held: readonly Role[]; children: ReactNode }) {
  if (can(held, ...roles)) return <>{children}</>;
  const names = roles.map((role) => ROLE_TEXT[role].label).join(' or ');
  return (
    <section className="panel">
      <p className="error-message" role="alert">
        This needs the {names} role, and you do not have it. Ask somebody with the Manage users role
        to give it to you.
      </p>
    </section>
  );
}

/**
 * The routed screens of somebody signed in, for the console's own page and for
 * the Tir Admin plugin. Screens take their `AdminApi` as a prop, so a test can
 * render one against a `FakeAdminApi`.
 */
export function AdminScreens({ api, info, me, callSlot }: {
  api: AdminApi;
  info: SessionInfo;
  /** The user's own screen, where this client is what signed them in. */
  me?: ReactNode;
  /** Where the call indicator goes. */
  callSlot: HTMLElement | null;
}) {
  const location = useLocation();
  const { roles } = info;
  const guard = (needed: readonly Role[], element: ReactNode) => <Require roles={needed} held={roles}>{element}</Require>;
  // The SIP section root redirects to the first screen in it the user may use.
  const sipHome = can(roles, 'manage-realms') ? routes.realms
    : can(roles, 'manage-realm-subscribers') ? routes.subscribers
      : can(roles, 'view-cluster-status') || !can(roles, 'manage-trunks') ? routes.registrations : routes.trunks;
  // Once opened, the phone stays mounted for as long as these screens are, so a call outlives a change of screen.
  const onPhone = location.pathname === routes.phone;
  const [phoneOpened, setPhoneOpened] = useState(false);
  if (onPhone && !phoneOpened) setPhoneOpened(true);
  const onMe = me !== undefined && location.pathname === routes.me;

  return (
    <LiveProvider api={api} enabled={can(roles, 'view-cluster-status')}>
      {roles.length === 0 && !onMe && !onPhone ? (
        <NoPermissionsScreen info={me === undefined ? undefined : info} />
      ) : (
        <Routes>
          <Route path={routes.home} element={<OverviewScreen api={api} />} />

          <Route path={routes.sip} element={<Navigate to={sipHome} replace />} />
          <Route path={routes.realms} element={guard(['manage-realms'], <RealmsScreen api={api} />)} />
          <Route path={routes.subscribers} element={guard(['manage-realm-subscribers'], <SubscribersScreen api={api} />)} />
          <Route path={routes.registrations} element={guard(['view-cluster-status'], <RegistrationsScreen api={api} />)} />
          <Route path={routes.presence} element={guard(['view-cluster-status'], <PresenceScreen api={api} />)} />
          <Route path={routes.trunks}element={guard(['manage-trunks'], <TrunksScreen api={api} />)} />

          <Route path={routes.calls} element={guard(['view-cluster-status'], <CallsScreen api={api} mayHangUp={can(roles, 'manage-cluster')} />)} />

          {/* Drawn by PhoneHost, below. */}
          <Route path={routes.phone} element={null} />

          <Route path={routes.media} element={guard(['manage-realms', 'view-cluster-status'], <MediaScreen api={api} />)} />

          <Route path={routes.security} element={guard(['view-cluster-status'], <SecurityScreen api={api} />)} />
          <Route path={routes.securityTls} element={guard(['view-cluster-status'], <TlsScreen api={api} />)} />

          <Route path={routes.users} element={guard(['manage-admin-users'], <UsersScreen api={api} username={info.username} />)} />
          {me !== undefined && <Route path={routes.me} element={me} />}

          <Route path={routes.settings} element={<SettingsScreen />} />

          <Route path={routes.diagnostics} element={<DiagnosticsScreen />} />
          <Route
            path={routes.softphone}
            element={<Suspense fallback={<Loading />}><SoftphoneScreen api={api} options={pageOptions(location.search)} /></Suspense>}
          />

          <Route path="*" element={<NotFoundScreen />} />
        </Routes>
      )}
      {phoneOpened && (
        <Suspense fallback={onPhone ? <Loading /> : null}>
          <PhoneHost api={api} roles={roles} visible={onPhone} indicator={callSlot} />
        </Suspense>
      )}
    </LiveProvider>
  );
}
