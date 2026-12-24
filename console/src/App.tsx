import { useState } from 'react';
import { Link, useLocation } from 'react-router-dom';
import type { AdminApi } from './api/AdminApi';
import { AdminScreens } from './app/AdminScreens';
import { sectionNavFor, topNav, visible } from './app/navigation';
import { routes } from './app/routes';
import logoUrl from './assets/athenasip_small_white.svg?url';
import { LoginScreen } from './auth/LoginScreen';
import type { Session } from './auth/Session';
import { SessionExpiry } from './auth/SessionExpiry';
import { describeWho } from './auth/roles';
import { useSession } from './auth/useSession';
import { SectionNav } from './components/SectionNav';
import { MeScreen } from './screens/MeScreen';

/**
 * The console's own page: top bar, section bar, and the routed screen, or the
 * sign-in screen while there is no session.
 */
export default function App({ api, session, loginHint }: { api: AdminApi; session: Session; loginHint?: string }) {
  const location = useLocation();
  const { info, expiresAt, ended } = useSession(session);
  const roles = info?.roles ?? [];
  const section = info ? sectionNavFor(location.pathname, roles) : undefined;
  const [callSlot, setCallSlot] = useState<HTMLElement | null>(null);

  const logOut = () => {
    // The token is forgotten here even if the node cannot be reached.
    void api.logout().catch(() => undefined).finally(() => session.signOut());
  };

  return (
    <div className="app-shell">
      <img className="app-watermark" src={logoUrl} alt="" aria-hidden="true" />

      <header className="topbar">
        <Link className="brand-link" to={routes.home}>
          <img className="app-logo" src={logoUrl} alt="" aria-hidden="true" />
          <span className="brand-name">AthenaSIP</span>
        </Link>
        {roles.length > 0 ? <SectionNav ariaLabel="Sections" items={visible(topNav, roles)} className="" /> : <span />}
        <div className="topbar-trailing">
          <span className="topbar-call-slot" ref={setCallSlot} />
          {info && (
            <>
              <SessionExpiry expiresAt={expiresAt} />
              <Link className="session-who" to={routes.me}>{describeWho(info)}</Link>
              <button className="secondary-button" type="button" onClick={logOut}>Log out</button>
            </>
          )}
        </div>
      </header>

      {section && section.items.length > 0 && (
        <div className="section-nav-slot">
          <SectionNav ariaLabel={section.ariaLabel} items={section.items} className="section-subnav" />
        </div>
      )}

      <main>
        <div className="admin-screen">
          {info ? (
            <AdminScreens
              api={api}
              info={info}
              callSlot={callSlot}
              me={<MeScreen api={api} info={info} expiresAt={expiresAt} onPasswordChanged={() => session.signOut('Your password was changed. Sign in with the new one.')} />}
            />
          ) : (
            // Rendered in place of the requested screen, so signing in lands there.
            <LoginScreen api={api} session={session} ended={ended} hint={loginHint} />
          )}
        </div>
      </main>
    </div>
  );
}
