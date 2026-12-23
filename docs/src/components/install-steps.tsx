import { Tabs } from "radix-ui";
import { type SystemId, installSteps } from "../content/site";
import { Code, inlineLink } from "./ui";

const systems: readonly { id: SystemId; label: string }[] = [
  { id: "windows", label: "Windows" },
  { id: "macos", label: "Mac" },
  { id: "linux", label: "Linux" },
];

export function SystemTabs({
  system,
  onSystem,
  children,
}: {
  system: SystemId;
  onSystem: (system: SystemId) => void;
  children: (system: SystemId) => React.ReactNode;
}) {
  return (
    <Tabs.Root
      value={system}
      onValueChange={(value) => onSystem(systems.find((item) => item.id === value)?.id ?? "windows")}
    >
      <Tabs.List aria-label="Your computer" className="inline-flex rounded-lg border bg-panel p-1">
        {systems.map((item) => (
          <Tabs.Trigger
            key={item.id}
            value={item.id}
            className="h-11 rounded-md px-5 text-dim hover:text-text data-[state=active]:bg-hover data-[state=active]:text-text"
          >
            {item.label}
          </Tabs.Trigger>
        ))}
      </Tabs.List>
      {systems.map((item) => (
        <Tabs.Content key={item.id} value={item.id} className="mt-6">
          {children(item.id)}
        </Tabs.Content>
      ))}
    </Tabs.Root>
  );
}

export function InstallSteps({ system, onSystem }: { system: SystemId; onSystem: (system: SystemId) => void }) {
  return (
    <SystemTabs system={system} onSystem={onSystem}>
      {(shown) => (
        <ol className="grid gap-7">
          {installSteps[shown].map((step, index) => (
            <li key={step.title} className="grid grid-cols-[2rem_minmax(0,1fr)] gap-x-3">
              {!step.otherwise && (
                <span
                  aria-hidden
                  className="grid size-8 place-items-center rounded-full bg-raised text-sm tabular-nums"
                >
                  {index + 1}
                </span>
              )}
              <div className="col-start-2 pt-1">
                <h3 className="font-semibold">{step.title}</h3>
                <p className="mt-1 max-w-prose text-dim">{step.text}</p>
                {step.code !== undefined && (
                  <div className="mt-3 max-w-md">
                    <Code>{step.code}</Code>
                  </div>
                )}
                {step.ffmpeg && (
                  <p className="mt-2 text-sm text-dim">
                    Or{" "}
                    <a href="https://ffmpeg.org/download.html" className={inlineLink}>
                      download FFmpeg from its website
                    </a>
                    . Skip this step if you already have it.
                  </p>
                )}
              </div>
            </li>
          ))}
        </ol>
      )}
    </SystemTabs>
  );
}
