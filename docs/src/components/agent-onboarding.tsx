import { Check, Copy } from "lucide-react";
import { useRef } from "react";
import chatgpt from "../assets/brands/chatgpt.svg";
import claude from "../assets/brands/claude.svg";
import grokBot from "../assets/brands/grok-bot.svg";
import muse from "../assets/brands/muse.svg";
import { agentOnboardingPrompt, agentSkillUrl } from "../content/site";
import { buttonStyle, inlineLink, useCopy } from "./ui";

const agents = [
  { name: "ChatGPT", mark: chatgpt },
  { name: "Claude", mark: claude },
  { name: "Grok Bot", mark: grokBot },
  { name: "Muse", mark: muse },
] as const;

const copyMessages = {
  idle: "",
  copied: "Prompt copied. Paste it into your agent.",
  failed: "Your browser didn’t allow copying. The prompt is selected, so you can copy it yourself.",
} as const;

/** One prompt for every agent, under the marks of the agents people ask about. */
export function AgentOnboarding() {
  const [state, copy] = useCopy(agentOnboardingPrompt);
  const prompt = useRef<HTMLTextAreaElement>(null);
  const copyPrompt = async () => {
    if ((await copy()) === "failed") {
      prompt.current?.focus();
      prompt.current?.select();
    }
  };
  return (
    <div className="rounded-lg border bg-panel px-5 pt-5 pb-3">
      <ul aria-label="Agents this prompt is for" className="flex flex-wrap gap-x-5 gap-y-3">
        {agents.map((agent) => (
          <li key={agent.name} className="flex items-center gap-2 font-medium">
            <img src={agent.mark} alt="" width={24} height={24} className="size-6" />
            {agent.name}
          </li>
        ))}
      </ul>
      <textarea
        ref={prompt}
        readOnly
        aria-label="Agent starter prompt"
        value={agentOnboardingPrompt}
        className="mt-4 block field-sizing-content min-h-24 w-full resize-none rounded-md border bg-window p-3 wrap-anywhere text-dim md:text-sm"
      />
      <div className="mt-4 flex flex-wrap items-center gap-x-5 gap-y-3">
        <button type="button" onClick={() => void copyPrompt()} className={buttonStyle.secondary}>
          {state === "copied" ? <Check aria-hidden /> : <Copy aria-hidden />}
          Copy agent prompt
        </button>
        <a href={agentSkillUrl} className={`${inlineLink} inline-flex h-11 items-center text-sm`}>
          Read the skill it points to
        </a>
      </div>
      <p role="status" className="mt-2 min-h-5 text-sm text-dim">
        {copyMessages[state]}
      </p>
    </div>
  );
}
