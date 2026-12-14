Tidies the tax table in `billing.tax` before more regions are added.
`standard_table` spelled out eight `TaxRule` literals; it now builds the same
eight rules, in the same order, from a new private helper `region_rules` that
gives one region its standard and its reduced rate. `rate_for` kept the
wildcard rate in a variable while it scanned the table for the region's own
rule; the lookup of one exact region and category moves into a new private
helper `rule_rate`, and `rate_for` asks it first for the customer's region and
then for `*`. No rate changes: a region's own rule still wins over the
wildcard whatever its rate, a region with no rule of its own still gets the
wildcard rate, and categories that are not taxable are still zero. No invoice
total changes and the public contracts are the same.
