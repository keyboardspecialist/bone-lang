module billing.change_tests

use billing.money.BasisPoints
use billing.money.Cents
use billing.pricing.Discount
use billing.pricing.DiscountPolicy
use billing.pricing.PolicyRecord
use billing.pricing.PricingError
use billing.pricing.Promo
use billing.pricing.PromoKind
use billing.pricing.PromoRecord
use billing.pricing.VolumeTier
use billing.pricing.order_discount

function policy() -> DiscountPolicy
effects { pure }
{
    return DiscountPolicy(PolicyRecord { tiers = [VolumeTier { min_subtotal = Cents(100_000), rate = BasisPoints(200) }], cap = BasisPoints(1_500) })
}

function percent(code: Text, rate: Int64, minimum: Int64) -> Promo
effects { pure }
{
    return Promo(PromoRecord { code = code, kind = PromoKind.percent_off(BasisPoints(rate)), min_subtotal = Cents(minimum), first_day = 1, last_day = 30, stackable = true })
}

function fixed(code: Text, cents: Int64, minimum: Int64) -> Promo
effects { pure }
{
    return Promo(PromoRecord { code = code, kind = PromoKind.amount_off(Cents(cents)), min_subtotal = Cents(minimum), first_day = 1, last_day = 30, stackable = true })
}

test "a later promotion's minimum ignores what earlier promotions took" {
    let discount = try order_discount(policy(), Cents(10_000), [fixed("A", 1_000, 0), percent("B", 500, 10_000)], 5) recover { found: Discount => found.value.promo.value == 1_450 && found.value.total.value == 1_450 && !found.value.capped, PricingError => false }
    let swapped = try order_discount(policy(), Cents(10_000), [percent("B", 500, 10_000), fixed("A", 1_000, 0)], 5) recover { found: Discount => found.value.promo.value == 1_500, PricingError => false }
    discount && swapped
}

test "the minimum is still met only after the volume discount" {
    let below = try order_discount(policy(), Cents(100_000), [fixed("A", 100, 0), percent("B", 500, 99_000)], 5) recover { found: Discount => false, promo_below_minimum(code, minimum) => code == "B" && minimum == 99_000, PricingError => false }
    let exact = try order_discount(policy(), Cents(100_000), [fixed("A", 100, 0), percent("B", 500, 98_000)], 5) recover { found: Discount => found.value.volume.value == 2_000 && found.value.promo.value == 4_995 && found.value.total.value == 6_995, PricingError => false }
    below && exact
}

test "amounts are still taken from what is left, and the cap still cuts promotions first" {
    let stacked = try order_discount(policy(), Cents(200_000), [percent("A", 1_000, 0), percent("B", 1_000, 196_000)], 5) recover { found: Discount => found.value.volume.value == 4_000 && found.value.promo.value == 26_000 && found.value.total.value == 30_000 && found.value.capped, PricingError => false }
    let expired = try order_discount(policy(), Cents(10_000), [fixed("A", 1_000, 0), percent("B", 500, 10_000)], 31) recover { found: Discount => false, promo_expired(code, day) => code == "A" && day == 31, PricingError => false }
    stacked && expired
}
