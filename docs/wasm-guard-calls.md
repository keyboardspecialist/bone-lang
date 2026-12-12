# Private represented match guard calls

The represented backend admits one direct guard call in a closure for the
bounded `item(n) if guard(n), item(_)` shape. The helper is a pure,
nongeneric, contract-free, non-entry leaf with one owned plain `Int64`
parameter and a plain `Bool` result. Admission joins the source arm, pattern
test and binding, staged operand, call catalog, normal Bool branch, and
fallback; it does not add general guard, indirect-call, handler, borrow or
writeback support. When that exception is used, the catalog census also
rejects another call nested in any represented guard. An ordinary call
outside guards remains allowed, and legacy compound guards remain unchanged
when the exception is not used.

The existing invoke and cleanup routes remain authoritative. A false guard
exits the arm scope and retains the scrutinee for the fallback. A helper
failure follows the call's local-or-pending failure route and pending resume,
preserving the helper's failure provenance.

The private `terminal-packets` developer checks exercise `guard(n) =
(8 / n) > 2` with inputs 2, 4 and 0. They check the true and false values
and the division-by-zero packet's helper arithmetic symbol and source span.
They also check a mixed direct-plus-compound guard rejection, an ordinary
non-guard call alongside the direct guard, and the legacy compound guard.
The pre-existing zero-argument guard-call rejection remains separate. This
is not a public CLI support claim or formal BR1 validation.
