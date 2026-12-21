# Merging Bone code by declaration

`bone merge` and `bone merge-file` combine two changes by what they do to
declarations instead of by lines of text. A conflict is a statement about the
program: "both sides changed `shop.catalog::discount`", "ours removed
`unused_helper` and theirs changed it", or "the merged package does not check
because theirs calls the old signature of `price_of`". It is never a pair of
text hunks.

## How a merge decides

Both commands match top-level declarations of base, ours and theirs by
identity, as `bone diff` does: the `@stable` token when one is declared, else
kind, module and name. A declaration's text is its formatter-normalized
source, including the `///` doc comments directly above it.

| Base → ours | Base → theirs | Result |
| --- | --- | --- |
| unchanged | changed | theirs' text |
| changed | unchanged | ours' text |
| changed | changed identically | that text |
| changed | changed differently | **conflict** |
| removed | unchanged (or removed) | removed |
| removed | changed | **conflict** |
| absent | added | added |
| added | added, same text | added once |
| added | added, different text | **conflict** |

Placement:

- Files and declaration order start from ours.
- A declaration that only theirs supplies (theirs added it, or moved it to
  another file) goes after the nearest declaration that precedes it in theirs
  and is in the same file of the result; when there is none, it goes at the end
  of that file. A file only theirs has is created.
- A declaration moved to another file on one side follows that side, while its
  text is still decided by the table above. A file that one side deleted and
  that has no declarations left is dropped.
- The imports of each file are merged as a set of imported names, whether
  written one per `use` line or grouped (`use a.b.{C, D}`): additions from
  either side are kept, removals by either side are applied. A line that loses
  all its names is deleted; a group that loses some is rewritten without them.
  A name the other side adds joins a group of its module when the chosen header
  has one; otherwise it gets a `use` line of its own after the existing ones.
- The `module` line of a file must be the same on both sides, or the merge
  reports a conflict for that file.
- Comments outside declarations are attached to the declaration below them (or
  to the file header or the end of the file) and come from ours unless only
  theirs changed them.

## Package mode: `bone merge`

```sh
bone merge [--dry-run] <base> <ours> <theirs> -o <output-directory>
```

Each input is a package directory or a single `.bone` file (all three of the
same kind). All three are compiled like `bone check`; if one does not check, the
command names it, shows its diagnostics and exits 1.

When no declaration conflicts, the merged files are formatted and the merged
package is compiled from memory. If it checks, it is written to the output
directory and the command prints one line per declaration taken from theirs,
added, removed or moved, the files written, and the `bone diff --no-source
--no-behavior` report from base to the merged package. The output directory must not exist yet, be empty, or be
ours' own package directory; in the last case only the files that change are
rewritten, all of them or none. `--dry-run` reports the same without writing
(and `-o` may then be omitted).

Only the package's `.bone` files are merged. Its manifest, `bone.package`, is
not: the merged package is checked with the dependencies that ours' manifest
names, and a merge written to a new directory does not copy the manifest.

Since the merged package is checked with ours' manifest, a declaration that
breaks one of its boundaries (`confine` and `deny` lines) is a semantic
conflict like any other. When ours or theirs changed what its boundary lines
mean relative to base's, judged as `bone diff` judges them, the merge prints a
line for that side:

```text
theirs   boundaries     narrowed for Console (shop.catalog)  (by theirs; ours' manifest is kept)
```

When theirs changed the boundaries and ours' lines do not mean the same as
theirs', that is a conflict, since theirs' change would be lost: the block
`conflict  boundaries of bone.package` shows what each side changed, and
nothing is written. `bone merge-file` cannot see manifests; the check after a
git merge enforces them.

If the merged package does **not** check, that is a semantic conflict: nothing
is written, the diagnostics are shown (their positions refer to the merged text,
which exists only in memory), and for each error the command names the
declaration it is in and which side last changed it, followed by what each side
changed and its contract delta. This is the case a text merge silently gets
wrong, for example when ours changes a function's signature while theirs adds a
call that uses the old one.

Conflicts are reported on standard output, one block per conflicting
declaration: its kind and `module::name`, what each side did, and each side's
contract delta against base in the wording of `bone diff` (for a declaration
both sides added, theirs is compared with ours). Under a declaration a side
added or removed, a line `holds:` lists the capabilities it holds in that side,
or held in base, when there are any. A summary count ends the
report and nothing is written.

Exit status: 0 merged (and written unless `--dry-run`); 1 conflicts, a merged
package that does not check, an input that does not check, or a write failure;
2 invalid arguments.

## Single-file mode and git: `bone merge-file`

```sh
bone merge-file <base> <ours> <theirs> [<path-label>]
```

The same declaration-level merge for one file, but parse-only: during a git
merge the rest of the package may be in flux, so nothing is type-checked. All
three inputs must parse; if one does not, the command exits 2 and leaves ours
unchanged, and git reports the file as conflicted.

On a clean merge, ours is overwritten with the formatted result and the
command exits 0. Otherwise ours is overwritten with the merged file in which
each conflicting declaration appears whole between markers, with everything
else already merged; a one-line summary per conflict goes to standard error and
the command exits 1:

```text
<<<<<<< ours
public function second(value: Int64) -> Int64
...
=======
public function second(value: Int64) -> Int64
...
>>>>>>> theirs
```

A declaration removed on one side and changed on the other shows the changed
declaration and an empty other side.

### Setting up git

Tell git which files use the driver, in `.gitattributes`:

```text
*.bone merge=bone
```

and define the driver (per repository, or with `--global`):

```sh
git config merge.bone.name "Bone declaration-level merge"
git config merge.bone.driver "bone merge-file %O %A %B %P"
```

Git remains the transport and the history store: it still finds the merge
base, stores the commits and moves them between repositories, and `git merge`
and `git rebase` work as before. What changes is that git's line-based merge is
no longer used for Bone files; git hands the three versions of each `.bone` file
to `bone merge-file`, which writes the result into the working tree. Without the
driver definition git silently falls back to its line merge, so define it in
every clone.

Because single-file mode cannot see across files, **run `bone check` (or `bone
test`) after every git merge or rebase**, or merge the packages with `bone merge`
instead. A change to a signature in one file and a new call of the old
signature in another file both merge cleanly file by file and are only caught
by checking the package.

## What is not solved

- Two different changes to the same declaration still conflict, even when they
  touch different lines of its body; someone has to decide.
- Declarations moved between files are only handled in package mode. In
  single-file mode a moved declaration looks like a removal in one file and an
  addition in another.
- A renamed declaration without a `@stable` token is a removal plus an
  addition; a rename on one side and a change on the other is a conflict.
- Declaration order within a file and comments outside declarations follow
  fixed rules, not a merge: a declaration only theirs adds may land in a
  different place than in theirs, both sides' edits to the same free comment
  keep ours, and a comment on the same line after a declaration stays attached
  to the text that follows it.
- Contract deltas compare clauses as text, so an equivalent rewording counts as
  a change.
