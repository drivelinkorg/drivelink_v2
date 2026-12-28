"""`hil.py confirm`, and the wiring question of a run: the user's yes to the wiring of a harness (hw_tests design §6).

`bench/confirm.py` stores the yes and decides what it covers. This is what a person or a client sees of it.
"""
from __future__ import annotations

from datetime import datetime
import json

from bench import confirm
from bench.inventory import read_bench

from .events import event_stream

VERSION = 1  # of `confirm --json`
KIND = 'wiring'  # of the question
CONFIRM, SKIP = 'confirm', 'skip'  # its choices
VSCODE = 'vscode'  # the client whose dialogs a person answers


RESET_ONCE = ('Is it wired like this? The board holds in its loader, and a yes lets the fixture reset it now, for this '
              'recovery only.')


def text(question, ending=None):
    """The question for a person: every line of the harness, what a yes takes back, and what it covers."""
    pins = max((len(line['pin']) for line in question['lines']), default=0)
    boards = max((len(line['board']) for line in question['lines']), default=0)
    found = [f"Harness {question['harness']!r} should connect:",
             *(f"  {line['board']:<{boards}}  {line['pin']:<{pins}}  -> {line['to']}  ({line['role']})"
               for line in question['lines'])]
    if ending:
        return '\n'.join([*found, ending])
    if question['withdraws']:
        found.append(f"This takes back the confirmation of {', '.join(question['withdraws'])}, which shares a board or the "
                     'fixture.')
    return '\n'.join([*found, f"Is it wired like this, with motor and driver supplies off? A yes covers every run of this "
                              f"harness for {question['hours']} hours."])


def ask(events, question, ending=None):
    """Put the question to whoever started the run or the command. Returns (choice, who chose it)."""
    return events.ask(KIND, text(question, ending), (CONFIRM, SKIP), harness=question)


class RunWiring:
    """What one `hil.py run` knows of the wiring: the stored confirmations, and the harnesses that the person skipped."""

    def __init__(self):
        self.skipped = set()

    def current(self, inventory):
        """The confirmation that lets the wired cases of this main start now, or None."""
        held = confirm.held_by(inventory)
        return None if inventory.harness.name in self.skipped else held

    def ask(self, inventory, events, by):
        """Ask for the harness of this main, once in a run."""
        name = inventory.harness.name
        if name in self.skipped:
            return
        bench = read_bench(inventory.path)
        refused = confirm.refusal(bench, name)
        if refused:
            events.note(refused)
        else:
            question = confirm.question(bench, name)
            choice, _ = ask(events, question)
            if choice == CONFIRM:
                confirm.confirm(bench.path, name, by, question['digest'])
                return
        self.skipped.add(name)


def may_reset(inventory, person):
    """Whether a recovery may reset the board through the fixture: with a valid confirmation, or a yes at this terminal
    that counts only now. Never raises: the recovery goes on without the fixture (hw_tests/D-52)."""
    name = inventory.harness.name
    try:
        if confirm.held_by(inventory):
            return True
        question = confirm.question(read_bench(inventory.path), name)
        if person:
            with event_stream(False) as events:
                if ask(events, question, RESET_ONCE)[0] == CONFIRM:
                    return True
    except (OSError, ValueError) as error:
        print(error)
    print(f'To reset the board through the fixture, confirm the harness and recover again: {confirm.command(name)}')
    return False


def states(bench, names=None):
    """The state of each harness of the bench file. An ended confirmation ends here."""
    held, found = confirm.refresh(bench), []
    for name, harness in bench.harnesses.items():
        if names is None or name in names:
            record = held.get(name)
            found.append(dict(harness=name, wired=harness.wired, boards=sorted(harness.holds()), fixture=harness.uses_fixture,
                              note=harness.note, confirmed=record and record.confirmed, expires=record and record.expires,
                              by=record and record.by))
    return found


def state_line(state):
    boards = ', '.join([*state['boards'], *(['the fixture'] if state['fixture'] else [])])
    if not state['wired']:
        return f"{state['harness']}: not wired ({boards})"
    if state['confirmed'] is None:
        return f"{state['harness']}: wired ({boards}), not confirmed"
    return f"{state['harness']}: wired ({boards}), confirmed until {until(state['expires'])} by {state['by']}"


def until(utc):
    """A stored time, on this computer's clock."""
    return datetime.fromisoformat(utc).astimezone().isoformat(' ', 'minutes')


def as_json(bench, names):
    """What a client shows before it asks. Stores nothing."""
    entries = []
    for state in states(bench, names):
        refused = confirm.refusal(bench, state['harness'])
        entries.append(dict(state, refused=refused, question=None if refused else confirm.question(bench, state['harness'])))
    return json.dumps(dict(version=VERSION, bench=str(bench.path), harnesses=entries), indent=2)


def confirm_cmd(args, person):
    """List the harnesses, or confirm or withdraw one. `person`: whether someone can answer at this terminal."""
    if args.withdraw:
        gone = confirm.withdraw(args.name)
        print(f'{args.name}: confirmation withdrawn' if gone else f'{args.name}: there was no confirmation')
        return 0
    bench = read_bench(args.inventory)
    if args.name and args.name not in bench.harnesses:
        raise ValueError(confirm.refusal(bench, args.name))
    names = [args.name] if args.name else None
    if args.json:
        print(as_json(bench, names))
        return 0
    if args.name is None:
        for state in states(bench):
            print(state_line(state))
        if not bench.harnesses:
            print(f'{bench.path} has no harness')
        return 0
    return confirm_one(bench, args, person)


def confirm_one(bench, args, person):
    states(bench)  # an ended confirmation is no longer one to withdraw
    question = confirm.question(bench, args.name)
    by = 'agent' if args.by_agent else VSCODE if args.client else 'terminal'
    if by == 'terminal':
        if not person:
            raise ValueError(f'the wiring is confirmed by a person: run `{confirm.command(args.name)}` at a terminal, or pass '
                             '--by-agent after the user said yes in chat. Nothing was stored')
        with event_stream(False) as events:
            choice, _ = ask(events, question)
        if choice != CONFIRM:
            print('Nothing was stored.')
            return 2
    record = confirm.confirm(bench.path, args.name, by, question['digest'])
    for name in question['withdraws']:
        print(f'{name}: confirmation withdrawn')
    print(f'{args.name}: confirmed until {until(record.expires)}')
    return 0
