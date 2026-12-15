# Reading `delta.txt`

`delta.txt` is what `bone diff` prints for the change. It compares the package
before the change with the package after it, declaration by declaration, and
ends with a summary. This page says what its lines mean and what they do not
tell you.

## Entries

Each entry starts with a header line naming the declaration as
`module.path::name`, marked `public` when it is:

- `changed`: the declaration's text differs. What changed besides its
  contract is named in parentheses: `(body)`, `(documentation)`,
  `(comments)`.
- `added`, `removed`.
- `affected`: a function whose text is the same, but which was seen to behave
  differently, because something it calls changed. An unchanged function that
  was not seen to behave differently has no entry.

## How the contract changed

Under a header, one line for each part of the declaration's contract that
differs: its signature, its effects, its capability parameters, `requires`
and `ensures` clauses added and removed, `fails` lines (and `fails order:
guards reordered` when the same guards are checked in another order), the
shape of a type. A `contract:` or `failure:` line then classifies the change
for callers: compatible, may break callers, or unknown.

These lines are complete: a change to a contract always appears here.

## Whether the new code honors its contract

Bone checks every `requires`, `ensures`, `fails` clause and refinement while a
program runs. `bone diff` uses that: it runs each changed or added function of
the new version on inputs that its `requires` admits. The inputs are the calls
the package's tests make to the function, and up to 200 generated ones. Each
distinct input counts once, so a function that takes only an enum is run on a
handful. Where some inputs are test calls the count reads `on n inputs (t from
the tests)` instead of `on n generated inputs`.

- `contract honored: on n inputs`: on every one of them the function
  returned, or failed with an error its contract allows.
- `contract broken: on b of n inputs`, followed by one input (`with:`) and
  what happened (`result:`). The run stopped on a contract: the function's
  own `ensures`, or a contract of something it calls, which is then named.
- `..., as before the change` or `on k of them as before the change`: the old
  version broke the same contract on the same input. That is a weakness the
  package already had, not something this change did.
- `stopped on a defect`: on those inputs the function stopped on something no
  contract describes, such as an arithmetic overflow or a missing map key.
- `not run: (reason)`: the function could not be run on generated inputs,
  for example because it takes a capability.
- A function that states no `ensures` and did not stop gets no line: there
  was nothing to check. The summary counts it.

## Whether it behaves as before

Every function that both versions have with the same signature is also run in
both versions on the same inputs (test calls and generated ones), and what
they did is compared.

- `behavior: same on n inputs`: no input told the versions apart. `k of which
  returned` says how many of those calls returned rather than failed.
- `behavior: differs on d of n inputs`, followed by one input (`with:`), what
  the old version did (`was:`) and what the new one does (`now:`). After a
  `;` the line sorts the differing inputs by what the new version did: `break
  a contract`, `refused by the new version` (its `requires` no longer admits
  the input), `stop on a defect`, or `allowed by the contract`; `no ensures to
  tell them apart` when the function states no `ensures`. A difference that is
  allowed by the contract is one the contract does not speak about: it may be
  exactly what the change intends, or it may be a mistake the contract is too
  weak to catch. The report cannot tell which. You have to decide that from
  the intent.
- `not compared: (reason)`.

## Source

Under an entry, the changed lines of the declaration, as in a unified diff:
`-` for a removed line, `+` for an added one, a few unchanged lines around
them, and `(n unchanged lines)` for a stretch left out. An added declaration
is shown whole.

A changed function whose two versions did the same on every input tried,
that broke no contract (not even as before), and whose contract, signature
and effects did not change has no entry. The summary names it on the line
`same behavior, contract kept, not listed:`. Its body did change; you can
read it with `./show`.

## Summary

The last lines count the changes to the public API, effects, authority,
contracts and failure, how many changed functions honor their contracts and
how many differ, and name the functions left out as above.

## What the report does not tell you

- It is evidence, not proof. The inputs are the calls the package's tests
  already make, plus inputs generated at random from the parameter types, the
  numbers and texts written in the code, and the values the tests build. A
  mistake that shows only for an unusual input can be missed, and then the
  report says `same` or `honored`, or leaves the function out.
- Some code is never run: a function that takes a capability or a function
  value, a method of an implementation, a test as a test (tests are run only
  to collect the calls they make). For these the report says `not run` and
  `not compared`, or, for methods and tests, shows only that the text
  changed. Nothing is known about their behavior except what you read.
- `honored` means the contract as written was kept. If the contract says
  little, that says little.
- The report does not know what the change is for. `differs` is not a
  verdict, and neither is `same`.
