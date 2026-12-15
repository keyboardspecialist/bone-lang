module billing.tax

use billing.money.BasisPoints
use billing.money.Cents
use billing.money.Rounding
use billing.money.allocate
use billing.money.allocation_limit
use billing.money.apply_rate
use billing.money.max_cents
use billing.pricing.TaxCategory

/// The rate of one category in one region. The region `*` stands for every
/// region that has no rule of its own for the category.
public record TaxRule {
    region: Text,
    category: TaxCategory,
    rate: BasisPoints,
}

/// The rules before they are checked.
public record TableRecord {
    rules: List<TaxRule>,
}

/// Tax rules with at most one rule for a region and category.
public type TaxTable = refined TableRecord where all i in 0 .. length(self.rules) {
    all j in 0 .. i { self.rules[j].region != self.rules[i].region || self.rules[j].category != self.rules[i].category }
}

/// The tax on all the lines of one category of an invoice.
public record TaxLine {
    category: TaxCategory,
    rate: BasisPoints,
    base: Cents,
    tax: Cents,
}

/// Whether category is taxed at all.
public function taxable(category: TaxCategory) -> Bool
effects { pure }
ensures { result == (category == TaxCategory.standard || category == TaxCategory.reduced) }
{
    return match category {
        standard => true
        reduced => true
        zero_rated => false
        exempt => false
    }
}

/// The rules the business starts with.
public function standard_table() -> TaxTable
effects { pure }
{
    return TaxTable(TableRecord {
            rules = [
                TaxRule { region = "*", category = TaxCategory.standard, rate = BasisPoints(500) },
                TaxRule { region = "*", category = TaxCategory.reduced, rate = BasisPoints(250) },
                TaxRule { region = "CA", category = TaxCategory.standard, rate = BasisPoints(725) },
                TaxRule { region = "CA", category = TaxCategory.reduced, rate = BasisPoints(300) },
                TaxRule { region = "NY", category = TaxCategory.standard, rate = BasisPoints(888) },
                TaxRule { region = "NY", category = TaxCategory.reduced, rate = BasisPoints(400) },
                TaxRule { region = "OR", category = TaxCategory.standard, rate = BasisPoints(0) },
                TaxRule { region = "OR", category = TaxCategory.reduced, rate = BasisPoints(0) },
            ],
        })
}

/// The rate for category in region: the region's own rule, else the rule
/// for every region, else zero. Categories that are not taxable are zero
/// everywhere.
public function rate_for(table: TaxTable, region: Text, category: TaxCategory) -> BasisPoints
effects { pure }
ensures { taxable(category) || result.value == 0 }
{
    if !taxable(category) {
        return BasisPoints(0)
    }
    var fallback = BasisPoints(0)
    for rule in table.value.rules {
        if rule.category == category {
            if rule.region == region {
                return rule.rate
            }
            if rule.region == "*" {
                fallback = rule.rate
            }
        }
    }
    return fallback
}

/// The tax on lines, given as category and net amount, for a customer in
/// region. Lines of one category are added up and taxed together, rounded
/// half up once per category, in the order the categories first appear. A
/// tax-exempt customer pays no tax, but still gets a line per category.
public function tax_breakdown(table: TaxTable, region: Text, exempt: Bool, lines: List<(TaxCategory, Cents)>) -> List<TaxLine>
effects { pure }
requires { sum line in lines { line.1.value } <= max_cents() }
ensures {
    sum tax_line in result { tax_line.base.value } == sum line in lines { line.1.value }
    all tax_line in result { tax_line.tax == apply_rate(tax_line.base, tax_line.rate, Rounding.half_up) }
    all line in lines { count tax_line in result { tax_line.category == line.0 } == 1 }
    !exempt || all tax_line in result { tax_line.tax.value == 0 }
}
{
    var order: List<TaxCategory> = []
    var bases: Map<TaxCategory, Int64> = [:]
    for line in lines {
        match get(bases, line.0) {
            some(base) => { bases[line.0] = base + line.1.value }
            none => {
                bases[line.0] = line.1.value
                order += [line.0]
            }
        }
    }
    var breakdown: List<TaxLine> = []
    for category in order {
        var rate = rate_for(table, region, category)
        if exempt {
            rate = BasisPoints(0)
        }
        let base = Cents(bases[category])
        breakdown += [TaxLine { category = category, rate = rate, base = base, tax = apply_rate(base, rate, Rounding.half_up) }]
    }
    return breakdown
}

/// The tax of all lines of a breakdown.
public function total_tax(breakdown: List<TaxLine>) -> Cents
effects { pure }
requires { sum tax_line in breakdown { tax_line.tax.value } <= max_cents() }
ensures { result.value == sum tax_line in breakdown { tax_line.tax.value } }
{
    var total = 0
    for tax_line in breakdown {
        total += tax_line.tax.value
    }
    return Cents(total)
}

/// The tax of breakdown shared out over lines, in proportion to each
/// line's net amount within its category, so that a single line can be
/// credited with its own tax.
public function tax_per_line(breakdown: List<TaxLine>, lines: List<(TaxCategory, Cents)>) -> List<Cents>
effects { pure }
requires {
    sum line in lines { line.1.value } <= allocation_limit()
    all tax_line in breakdown { tax_line.tax.value <= tax_line.base.value && tax_line.base.value == sum line in lines { if line.0 == tax_line.category { line.1.value } else { 0 } } }
}
ensures { length(result) == length(lines) }
{
    var shares: List<Cents> = []
    for line in lines {
        shares += [Cents(0)]
    }
    for tax_line in breakdown {
        var weights: List<Int64> = []
        for line in lines {
            if line.0 == tax_line.category {
                weights += [line.1.value]
            } else {
                weights += [0]
            }
        }
        if tax_line.base.value > 0 {
            let parts = allocate(tax_line.tax, weights)
            for i in 0 .. length(lines) {
                if weights[i] > 0 {
                    shares[i] = parts[i]
                }
            }
        }
    }
    return shares
}
