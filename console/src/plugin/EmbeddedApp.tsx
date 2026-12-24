import { useEffect, useState } from 'react';
import { useLocation } from 'react-router-dom';
import type { AdminApi } from '../api/AdminApi';
import { errorMessage, isAbort } from '../api/errors';
import { AdminScreens } from '../app/AdminScreens';
import { sectionNavFor, topNav, visible } from '../app/navigation';
import type { Session } from '../auth/Session';
import { useSession } from '../auth/useSession';
import { SectionNav } from '../components/SectionNav';
import { Loading } from '../components/Status';

/**
 * The screens as they are drawn in Tir Admin: the sections and the screen. The
 * console's bar has the brand, who is signed on and the way to sign out.
 */
export function EmbeddedApp({ api, session }: { api: AdminApi; session: Session }) {
  const location = useLocation();
  const { info } = useSession(session);
  const [failure, setFailure] = useState<string>();
  const [attempt, setAttempt] = useState(0);
  const [callSlot, setCallSlot] = useState<HTMLElement | null>(null);

  useEffect(() => {
    const abort = new AbortController();
    setFailure(undefined);
    api.session(undefined, abort.signal).then(
      (found) => { if (!abort.signal.aborted) session.signIn(undefined, found); },
      (cause: unknown) => { if (!abort.signal.aborted && !isAbort(cause)) setFailure(errorMessage(cause)); },
    );
    return () => abort.abort();
  }, [api, session, attempt]);

  const roles = info?.roles ?? [];
  const section = info ? sectionNavFor(location.pathname, roles) : undefined;

  return (
    <div className="app-shell app-embedded">
      <header className="topbar">
        <span />
        {roles.length > 0 ? <SectionNav ariaLabel="Sections" items={visible(topNav, roles)} className="" /> : <span />}
        <div className="topbar-trailing"><span className="topbar-call-slot" ref={setCallSlot} /></div>
      </header>

      {section && section.items.length > 0 && (
        <div className="section-nav-slot">
          <SectionNav ariaLabel={section.ariaLabel} items={section.items} className="section-subnav" />
        </div>
      )}

      <main>
        <div className="admin-screen">
          {info && <AdminScreens api={api} info={info} callSlot={callSlot} />}
          {!info && failure === undefined && <Loading />}
          {!info && failure !== undefined && (
            <section className="panel">
              <p className="error-message" role="alert">Could not ask the node what you may do: {failure}</p>
              <div className="button-row">
                <button className="primary-button" type="button" onClick={() => setAttempt((count) => count + 1)}>Try again</button>
              </div>
            </section>
          )}
        </div>
      </main>
    </div>
  );
}
