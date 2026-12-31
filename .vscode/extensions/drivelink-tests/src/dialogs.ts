// The words and buttons of every dialog that stands before or in a run. Closing one never confirms the wiring and never
// starts an attended case.

import type { Case, Harness, QuestionEvent } from './contract.ts';
import { closingChoice } from './run.ts';

export interface Dialog {
  text: string;
  detail: string;
  choices: string[];
  /** The choice that closing the dialog gives. Without it the dialog gets a Cancel button. */
  closing?: string;
}

/** Shows a modal dialog. Resolves to the choice, or to undefined for Cancel and a closed dialog. */
export type Ask = (dialog: Dialog) => Promise<string | undefined>;

export const START = 'Start, I am at the bench';
export const RECOVER = 'Recover';

export function attendedDialog(found: Case): Dialog {
  return {
    text: 'This case needs a person at the bench.',
    detail: `${found.id}\n\nIt asks questions while it runs, which only somebody at the board can answer.`,
    choices: [START],
  };
}

export function questionDialog(question: QuestionEvent): Dialog {
  const closing = closingChoice(question);
  const { text, detail } = question.harness ? wiring(question.harness) : { text: question.text, detail: question.case };
  return {
    text,
    detail: [detail, closing === undefined ? 'Cancel stops the run and restores the board.' : `Closing this dialog means "${closing}".`]
      .filter(Boolean).join('\n\n'),
    choices: question.choices,
    ...(closing === undefined ? {} : { closing }),
  };
}

/** The lines to look at, and what a yes covers. The font of a dialog has no columns. */
function wiring({ harness, lines, withdraws, hours }: Harness): { text: string; detail: string } {
  return {
    text: `Is the harness "${harness}" wired like this, with motor and driver supplies off?`,
    detail: [
      lines.map(({ board, pin, to, role }) => `${board} ${pin} → ${to} (${role})`).join('\n'),
      ...(withdraws.length > 0
        ? [`"confirm" takes back the confirmation of ${withdraws.join(', ')}, which shares a board or the fixture.`] : []),
      `"confirm" covers every run of this harness for ${hours} hours. "skip" leaves its cases out and starts the others.`,
    ].join('\n\n'),
  };
}

export const RECOVER_DIALOG: Dialog = {
  text: 'Recover the boards whose last run left them changed?',
  detail: 'It flashes the normal image and restores the saved layout. It may reset the H723 through the wire of the fixture. If '
    + 'the wiring isn\'t confirmed then, it asks in the terminal first. Without a pending recovery it does nothing.',
  choices: [RECOVER],
};
