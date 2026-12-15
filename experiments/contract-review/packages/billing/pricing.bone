module billing.pricing

use billing.money.BasisPoints
use billing.money.Cents
use billing.money.Rounding
use billing.money.apply_rate
use billing.money.min_of

/// How a product is taxed. Which rate applies depends on the region too.
public enum TaxCategory {
    standard,
    reduced,
    zero_rated,
    exempt,
}

/// A lower unit price for orders of at least min_quantity.
public record PriceBreak {
    min_quantity: Int64,
    unit_cents: Cents,
}

/// A product before it is checked.
public record ProductRecord {
    sku: Text,
    name: Text,
    category: TaxCategory,
    list_cents: Cents,
    breaks: List<PriceBreak>,
}

/// A product with a list price of at most 100,000.00 and price breaks
/// that rise in quantity and fall in price, all below the list price.
public type Product = refined ProductRecord where length(self.sku) > 0 && self.list_cents.value > 0 && self.list_cents.value <= 10_000_000 && all i in 0 .. length(self.breaks) {
    self.breaks[i].min_quantity > 1 && self.breaks[i].unit_cents.value < self.list_cents.value && (i == 0 || self.breaks[i].min_quantity > self.breaks[i - 1].min_quantity && self.breaks[i].unit_cents.value < self.breaks[i - 1].unit_cents.value)
}

/// A quantity on one line of an order.
public type Quantity = refined Int64 where self > 0 && self <= 10_000

/// What a promotion takes off.
public enum PromoKind {
    percent_off(rate: BasisPoints),
    amount_off(amount: Cents),
}

/// A promotion before it is checked.
public record PromoRecord {
    code: Text,
    kind: PromoKind,
    /// The smallest subtotal, after the volume discount, it applies to.
    min_subtotal: Cents,
    first_day: Int64,
    last_day: Int64,
    /// Whether it may be combined with other promotions.
    stackable: Bool,
}

/// A promotion valid from first_day to last_day, both included.
public type Promo = refined PromoRecord where length(self.code) > 0 && self.first_day <= self.last_day

/// The volume discount rate for subtotals of at least min_subtotal.
public record VolumeTier {
    min_subtotal: Cents,
    rate: BasisPoints,
}

/// The discount rules before they are checked.
public record PolicyRecord {
    tiers: List<VolumeTier>,
    /// The most all discounts together may take off a subtotal.
    cap: BasisPoints,
}

/// Discount rules whose tiers rise in subtotal and in rate, each rate within
/// the cap.
public type DiscountPolicy = refined PolicyRecord where all i in 0 .. length(self.tiers) {
    self.tiers[i].rate.value <= self.cap.value && (i == 0 || self.tiers[i].min_subtotal.value > self.tiers[i - 1].min_subtotal.value && self.tiers[i].rate.value >= self.tiers[i - 1].rate.value)
}

/// The discount on one order, split by where it came from.
public record DiscountRecord {
    volume: Cents,
    promo: Cents,
    total: Cents,
    /// Whether the cap cut the discount down.
    capped: Bool,
}

/// A discount whose parts add up.
public type Discount = refined DiscountRecord where self.total.value == self.volume.value + self.promo.value

/// Why a product or a promotion was refused.
public enum PricingError {
    unknown_product(sku: Text),
    duplicate_product(sku: Text),
    unknown_promo(code: Text),
    promo_expired(code: Text, day: Int64),
    promo_below_minimum(code: Text, minimum: Int64),
    promo_not_stackable(code: Text),
}

/// A product with no price breaks.
public function simple_product(sku: Text, name: Text, category: TaxCategory, list_cents: Cents) -> Product
effects { pure }
requires { length(sku) > 0 && list_cents.value > 0 && list_cents.value <= 10_000_000 }
ensures { result.value.sku == sku && result.value.list_cents == list_cents && length(result.value.breaks) == 0 }
{
    return Product(ProductRecord { sku = sku, name = name, category = category, list_cents = list_cents, breaks = [] })
}

/// Adds product to catalog under its sku.
public function add_product(catalog: inout Map<Text, Product>, product: Product) -> ()
effects { fails<PricingError> }
ensures { catalog[product.value.sku] == product && length(catalog) == length(old(catalog)) + 1 }
fails { PricingError.duplicate_product(product.value.sku) when get(catalog, product.value.sku) != Option.none }
{
    catalog[product.value.sku] = product
}

/// The product with sku.
public function find_product(catalog: Map<Text, Product>, sku: Text) -> Product
effects { fails<PricingError> }
ensures { result == catalog[sku] }
fails { PricingError.unknown_product(sku) when get(catalog, sku) == Option.none }
{
    return catalog[sku]
}

/// The product with a price break added: below quantity min_quantity the
/// price is unchanged, from it on it is at most unit_cents. Breaks already
/// there for min_quantity or more are dropped when unit_cents undercuts
/// them, so the breaks keep falling.
public function with_break(product: Product, min_quantity: Int64, unit_cents: Cents) -> Product
effects { pure }
requires {
    min_quantity > 1 && min_quantity <= 10_000
    unit_cents.value < unit_price(product, Quantity(min_quantity)).value
}
ensures { unit_price(result, Quantity(min_quantity)) == unit_cents }
{
    var fields = product.value
    var kept: List<PriceBreak> = []
    for existing in fields.breaks {
        if existing.min_quantity < min_quantity {
            kept += [existing]
        } else if existing.min_quantity > min_quantity && existing.unit_cents.value < unit_cents.value {
            kept += [existing]
        }
    }
    var placed: List<PriceBreak> = []
    var done = false
    for existing in kept {
        if !done && existing.min_quantity > min_quantity {
            placed += [PriceBreak { min_quantity = min_quantity, unit_cents = unit_cents }]
            done = true
        }
        placed += [existing]
    }
    if !done {
        placed += [PriceBreak { min_quantity = min_quantity, unit_cents = unit_cents }]
    }
    fields.breaks = placed
    return Product(fields)
}

/// The unit price of product for an order of quantity: the price of the
/// largest break the quantity reaches, or the list price.
public function unit_price(product: Product, quantity: Quantity) -> Cents
effects { pure }
ensures { result.value <= product.value.list_cents.value }
{
    var price = product.value.list_cents
    for price_break in product.value.breaks {
        if quantity.value >= price_break.min_quantity {
            price = price_break.unit_cents
        }
    }
    return price
}

/// The price of quantity units of product before discounts.
public function extended_price(product: Product, quantity: Quantity) -> Cents
effects { pure }
ensures { result.value == unit_price(product, quantity).value * quantity.value }
{
    return Cents(unit_price(product, quantity).value * quantity.value)
}

/// The volume discount rate for subtotal: the rate of the highest tier it
/// reaches, or zero below the first tier.
public function volume_rate(policy: DiscountPolicy, subtotal: Cents) -> BasisPoints
effects { pure }
ensures { result.value <= policy.value.cap.value }
{
    var rate = BasisPoints(0)
    for tier in policy.value.tiers {
        if subtotal.value >= tier.min_subtotal.value {
            rate = tier.rate
        }
    }
    return rate
}

/// Checks that promo applies on day to an order whose subtotal after the
/// volume discount is amount.
public function check_promo(promo: Promo, amount: Cents, day: Int64) -> ()
effects { fails<PricingError> }
fails {
    PricingError.promo_expired(promo.value.code, day) when day < promo.value.first_day || day > promo.value.last_day
    PricingError.promo_below_minimum(promo.value.code, promo.value.min_subtotal.value) when amount.value < promo.value.min_subtotal.value
}
{
}

/// What promo takes off amount: a percentage rounded half up, or a fixed
/// amount but never more than amount.
public function promo_amount(promo: Promo, amount: Cents) -> Cents
effects { pure }
ensures { result.value <= amount.value }
{
    return match promo.value.kind {
        percent_off(rate) => apply_rate(amount, rate, Rounding.half_up)
        amount_off(off) => Cents(min_of(off.value, amount.value))
    }
}

/// The promotion with code.
public function find_promo(promos: Map<Text, Promo>, code: Text) -> Promo
effects { fails<PricingError> }
ensures { result == promos[code] }
fails { PricingError.unknown_promo(code) when get(promos, code) == Option.none }
{
    return promos[code]
}

/// The discount on an order with subtotal on day. The volume discount is
/// taken first, from the subtotal, rounded down. Then each promotion, in
/// order, is taken from what is left after the discounts before it, and
/// must apply to that amount. A promotion that is not stackable may only be
/// used alone. All together are cut down to the policy's cap of the
/// subtotal, rounded down, taking the cut from the promotions first.
public function order_discount(policy: DiscountPolicy, subtotal: Cents, promos: List<Promo>, day: Int64) -> Discount
effects { fails<PricingError> }
ensures {
    result.value.total.value <= subtotal.value
    result.value.total.value <= apply_rate(subtotal, policy.value.cap, Rounding.down).value
    result.value.volume.value <= apply_rate(subtotal, volume_rate(policy, subtotal), Rounding.down).value
}
fails {
    promo_not_stackable(_)
    promo_expired(_, _)
    promo_below_minimum(_, _)
}
{
    if length(promos) > 1 {
        for promo in promos {
            if !promo.value.stackable {
                fail PricingError.promo_not_stackable(promo.value.code)
            }
        }
    }
    let volume = apply_rate(subtotal, volume_rate(policy, subtotal), Rounding.down)
    var left = subtotal.value - volume.value
    var promo_total = 0
    for promo in promos {
        try check_promo(promo, Cents(left), day)
        let off = promo_amount(promo, Cents(left))
        promo_total += off.value
        left -= off.value
    }
    let cap = apply_rate(subtotal, policy.value.cap, Rounding.down).value
    var volume_part = volume.value
    var promo_part = promo_total
    var capped = false
    if volume_part + promo_part > cap {
        capped = true
        promo_part = cap - volume_part
        if promo_part < 0 {
            promo_part = 0
            volume_part = cap
        }
    }
    return Discount(DiscountRecord {
            volume = Cents(volume_part),
            promo = Cents(promo_part),
            total = Cents(volume_part + promo_part),
            capped = capped,
        })
}

/// The name of category, as statements print it.
public function category_name(category: TaxCategory) -> Text
effects { pure }
{
    return match category {
        standard => "standard"
        reduced => "reduced"
        zero_rated => "zero"
        exempt => "exempt"
    }
}

/// The category named text, the inverse of category_name.
public function parse_category(text: Text) -> Option<TaxCategory>
effects { pure }
ensures {
    match result {
        some(category) => category_name(category) == text
        none => true
    }
}
{
    for category in [TaxCategory.standard, TaxCategory.reduced, TaxCategory.zero_rated, TaxCategory.exempt] {
        if category_name(category) == text {
            return Option.some(category)
        }
    }
    return Option.none
}
