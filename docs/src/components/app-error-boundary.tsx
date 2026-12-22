import { Component, type ErrorInfo, type ReactNode } from "react";
import {
  agentSkillUrl,
  docsUrl,
  releaseLinuxDebUrl,
  releaseMacDmgUrl,
  releasePageUrl,
  releaseVersion,
  releaseZipUrl,
} from "../content/site";

type Props = { children: ReactNode };
type State = { failed: boolean };

/**
 * Keeps a rendering fault from emptying the document.
 *
 * Without a boundary, one throw anywhere in the tree unmounts the React root
 * and leaves a blank page with no way forward. The fallback below repeats the
 * only three things a visitor comes here for, so a broken render still ends in
 * a download, the docs, or the agent skill.
 */
export class AppErrorBoundary extends Component<Props, State> {
  override state: State = { failed: false };

  static getDerivedStateFromError(): State {
    return { failed: true };
  }

  override componentDidCatch(error: Error, info: ErrorInfo) {
    console.error("VidChopper site failed to render.", error, info);
  }

  override render() {
    if (!this.state.failed) return this.props.children;

    return (
      <main className="noscript-onboarding" data-route-focus>
        <h1>This page didn’t load, but the downloads still work</h1>
        <p>
          Reload to try again, or go straight to a download, the guides or the
          agent skill.
        </p>
        <nav aria-label="Recovery starting points">
          <a href={releaseZipUrl}>Download {releaseVersion} for Windows</a>
          <a href={releaseMacDmgUrl}>Download {releaseVersion} for Mac</a>
          <a href={releaseLinuxDebUrl}>Download {releaseVersion} for Ubuntu</a>
          <a href={releasePageUrl}>View {releaseVersion} release details</a>
          <a href={docsUrl}>Read the guides</a>
          <a href={agentSkillUrl}>Read the agent skill</a>
          <a href="/">Reload the site</a>
        </nav>
      </main>
    );
  }
}
