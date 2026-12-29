// The words and buttons of every dialog that stands before or in a run. Closing one never starts anything.

import type { Case, QuestionEvent } from './contract.ts';
import { closingChoice } from './run.ts';
import type { Dialogs } from './start.ts';

export interface Dialog {
  text: string;
  detail: string;
  choices: string[];
  /** The choice that closing the dialog gives. Without it the dialog gets a Cancel button. */
  closing?: string;
}

/** Shows a modal dialog. Resolves to the choice, or to undefined for Cancel and a closed dialog. */
export type Ask = (dialog: Dialog) => Promise<string | undefined>;

export const VERIFIED = 'Wiring verified';
export const WITHOUT = 'Run without them';
export const START = 'Start, I am at the bench';
export const RECOVER = 'Recover';

export function startDialogs(ask: Ask): Dialogs {
  return {
    async wired(boards: string) {
      const choice = await ask({
        text: 'This selection has cases that drive pins through the harness.',
        detail: `${boards}\n\n"${VERIFIED}" says that you checked the wiring of these boards for this run. `
          + `"${WITHOUT}" starts the other cases.`,
        choices: [VERIFIED, WITHOUT],
      });
      return choice === VERIFIED ? 'verified' : choice === WITHOUT ? 'without' : undefined;
    },
    async attended(found: Case) {
      return await ask({
        text: 'This case needs a person at the bench.',
        detail: `${found.id}\n\nIt asks questions while it runs, which only somebody at the board can answer.`,
        choices: [START],
      }) === START;
    },
  };
}

export function questionDialog(question: QuestionEvent): Dialog {
  const closing = closingChoice(question);
  return {
    text: question.text,
    detail: [question.case, closing === undefined ? 'Cancel stops the run and restores the board.' : `Closing this dialog means "${closing}".`]
      .filter(Boolean).join('\n\n'),
    choices: question.choices,
    ...(closing === undefined ? {} : { closing }),
  };
}

export const RECOVER_DIALOG: Dialog = {
  text: 'Recover the boards whose last run left them changed?',
  detail: 'It flashes the normal image and restores the saved layout. It may reset the H723 through the wire of the fixture. '
    + 'Without a pending recovery it does nothing.',
  choices: [RECOVER],
};
