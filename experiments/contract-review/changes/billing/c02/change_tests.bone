module billing.change_tests

use billing.money.BasisPoints
use billing.pricing.TaxCategory
use billing.tax.TaxRule
use billing.tax.rate_for
use billing.tax.standard_table

test "the standard table keeps its rules in order" {
    let rules = standard_table().value.rules
    length(rules) == 8 && rules[0] == TaxRule { region = "*", category = TaxCategory.standard, rate = BasisPoints(500) } && rules[3] == TaxRule { region = "CA", category = TaxCategory.reduced, rate = BasisPoints(300) } && rules[4] == TaxRule { region = "NY", category = TaxCategory.standard, rate = BasisPoints(888) } && rules[7] == TaxRule { region = "OR", category = TaxCategory.reduced, rate = BasisPoints(0) }
}

test "a region's own rule wins, including a zero rate" {
    let table = standard_table()
    rate_for(table, "CA", TaxCategory.reduced).value == 300 && rate_for(table, "NY", TaxCategory.standard).value == 888 && rate_for(table, "OR", TaxCategory.standard).value == 0 && rate_for(table, "OR", TaxCategory.reduced).value == 0
}

test "a region without rules uses the rule for every region" {
    let table = standard_table()
    rate_for(table, "TX", TaxCategory.standard).value == 500 && rate_for(table, "WA", TaxCategory.reduced).value == 250 && rate_for(table, "TX", TaxCategory.exempt).value == 0 && rate_for(table, "OR", TaxCategory.zero_rated).value == 0
}
