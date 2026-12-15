module dispatch.pricing

use dispatch.geo.Point
use dispatch.geo.Zone
use dispatch.geo.zone_of
use dispatch.parcels.Order
use dispatch.parcels.Parcel
use dispatch.parcels.Priority
use dispatch.parcels.chargeable_grams
use dispatch.parcels.max_parcels_per_order
use dispatch.time.ceil_div
use dispatch.time.larger
use dispatch.time.round_div
use dispatch.time.smaller

/// A share in whole percent.
public type Percent = refined Int64 where self >= 0 && self <= 100

/// The fees of a tariff before they are checked, in cents.
public record RawTariff {
    central: Int64,
    inner: Int64,
    outer: Int64,
    remote: Int64,
    fuel_percent: Int64,
    minimum: Int64,
}

/// A tariff: base fees that do not fall as zones get farther, a fuel
/// surcharge of at most half, and a minimum fee in whole multiples of 5
/// cents.
public type Tariff = refined RawTariff where self.central > 0 && self.central <= self.inner && self.inner <= self.outer && self.outer <= self.remote && self.remote <= 100000 && self.fuel_percent >= 0 && self.fuel_percent <= 50 && self.minimum >= 0 && self.minimum <= 100000 && self.minimum % 5 == 0

/// How one parcel's fee is made up, in cents.
public record FeeLine {
    parcel: Text,
    zone: Zone,
    base: Int64,
    weight: Int64,
    priority: Int64,
    handling: Int64,
    total: Int64,
}

/// The price of an order before it is checked, in cents.
public record RawQuote {
    order: Text,
    lines: List<FeeLine>,
    subtotal: Int64,
    discount: Int64,
    fuel: Int64,
    total: Int64,
}

/// The price of an order, in cents: the fee of each parcel, their sum, the
/// discount for several parcels, the fuel surcharge and what is charged.
/// No amount is negative or above ten million.
public type Quote = refined RawQuote where (all l in self.lines { l.total >= 0 && l.total <= 1000000 && l.priority >= 0 && l.priority <= l.total }) && self.subtotal == (sum l in self.lines { l.total }) && self.subtotal <= 10000000 && self.discount >= 0 && self.discount <= self.subtotal && self.fuel >= 0 && self.fuel <= self.subtotal && self.total >= 0 && self.total <= 10000000

/// Why an order cannot be priced or a credit applied.
public enum PricingError {
    empty_order(id: Text),
    credit_too_large(credit: Int64, total: Int64),
}

/// The courier's current tariff.
public function standard_tariff() -> Tariff
effects { pure }
{
    return Tariff(RawTariff { central = 450, inner = 650, outer = 950, remote = 1500, fuel_percent = 8, minimum = 500 })
}

/// The base fee of tariff for a parcel to zone.
public function zone_fee(tariff: Tariff, zone: Zone) -> Int64
effects { pure }
ensures { result >= tariff.value.central && result <= tariff.value.remote }
{
    let t = tariff.value
    return match zone {
        central => t.central
        inner => t.inner
        outer => t.outer
        remote => t.remote
    }
}

/// share percent of amount, rounded to the nearest cent, a half up.
public function percent_of(amount: Int64, share: Percent) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 1000000000 }
ensures { result >= 0 && result <= amount }
{
    return round_div(amount * share.value, 100)
}

/// The weight charge for chargeable grams: nothing up to 2 kg, 1.50 up to
/// 5 kg, 3.50 up to 10 kg, and above that 3.50 and 0.60 for every started
/// kilogram over 10.
public function weight_charge(grams: Int64) -> Int64
effects { pure }
requires { grams >= 0 && grams <= 1000000 }
ensures {
    result >= 0
    grams > 2000 || result == 0
}
{
    if grams <= 2000 {
        return 0
    }
    if grams <= 5000 {
        return 150
    }
    if grams <= 10000 {
        return 350
    }
    return 350 + ceil_div(grams - 10000, 1000) * 60
}

/// The surcharge for priority on a base fee: half the base for express,
/// the whole base but at least 8.00 for same-day, nothing for standard.
public function priority_surcharge(priority: Priority, base: Int64) -> Int64
effects { pure }
requires { base >= 0 && base <= 1000000 }
ensures { result >= 0 }
{
    return match priority {
        standard => 0
        express => round_div(base, 2)
        same_day => larger(base, 800)
    }
}

/// The charge for handling with care: 2.50 for a fragile parcel and 1.00
/// for one that needs a signature.
public function handling_charge(parcel: Parcel) -> Int64
effects { pure }
ensures { result >= 0 && result <= 350 }
{
    var charge = 0
    if parcel.fragile {
        charge += 250
    }
    if parcel.signature {
        charge += 100
    }
    return charge
}

/// The fee for one parcel sent from depot under tariff.
public function parcel_fee(tariff: Tariff, depot: Point, parcel: Parcel) -> FeeLine
effects { pure }
ensures {
    result.parcel == parcel.id
    result.total == result.base + result.weight + result.priority + result.handling
}
{
    let zone = zone_of(depot, parcel.destination)
    let base = zone_fee(tariff, zone)
    let weight = weight_charge(chargeable_grams(parcel))
    let priority = priority_surcharge(parcel.priority, base)
    let handling = handling_charge(parcel)
    return FeeLine { parcel = parcel.id, zone = zone, base = base, weight = weight, priority = priority, handling = handling, total = base + weight + priority + handling }
}

/// The discount for an order of parcels: none for one, 5 percent for two
/// to four, 10 percent for five to nine, 15 percent for ten or more.
public function volume_discount(parcels: Int64) -> Percent
effects { pure }
requires { parcels >= 0 }
{
    if parcels >= 10 {
        return Percent(15)
    }
    if parcels >= 5 {
        return Percent(10)
    }
    if parcels >= 2 {
        return Percent(5)
    }
    return Percent(0)
}

/// cents rounded to the nearest multiple of 5; 2.5 cents rounds up.
public function round_to_nickel(cents: Int64) -> Int64
effects { pure }
requires { cents >= 0 && cents <= 1000000000000 }
ensures {
    result % 5 == 0
    result - cents <= 2 && cents - result <= 2
}
{
    return round_div(cents, 5) * 5
}

/// The price of order sent from depot under tariff. The parcel fees are
/// added up, the volume discount taken off, the fuel surcharge added to
/// what is left, and the result rounded to 5 cents, but never below the
/// tariff's minimum.
public function quote(tariff: Tariff, depot: Point, order: Order) -> Quote
effects { fails<PricingError> }
requires { length(order.parcels) <= max_parcels_per_order() }
ensures {
    result.value.order == order.id
    length(result.value.lines) == length(order.parcels)
    result.value.total >= tariff.value.minimum
    result.value.total % 5 == 0
}
fails { PricingError.empty_order(order.id) when length(order.parcels) == 0 }
{
    var lines: List<FeeLine> = []
    var subtotal = 0
    for parcel in order.parcels {
        let line = parcel_fee(tariff, depot, parcel)
        lines += [line]
        subtotal += line.total
    }
    let discount = percent_of(subtotal, volume_discount(length(order.parcels)))
    let discounted = subtotal - discount
    let fuel = percent_of(discounted, Percent(tariff.value.fuel_percent))
    let total = larger(round_to_nickel(discounted + fuel), tariff.value.minimum)
    return Quote(RawQuote { order = order.id, lines = lines, subtotal = subtotal, discount = discount, fuel = fuel, total = total })
}

/// Takes a customer's credit off a quote, never below the tariff minimum,
/// and returns the part of the credit that was used.
public function apply_credit(price: inout Quote, credit: Int64, tariff: Tariff) -> Int64
effects { fails<PricingError> }
requires { credit >= 0 && price.value.total >= tariff.value.minimum }
ensures {
    result >= 0 && result <= credit
    price.value.total == old(price).value.total - result
}
fails { PricingError.credit_too_large(credit, price.value.total) when credit > price.value.total }
{
    let raw = price.value
    let used = smaller(credit, raw.total - tariff.value.minimum)
    price = Quote(RawQuote { order = raw.order, lines = raw.lines, subtotal = raw.subtotal, discount = raw.discount, fuel = raw.fuel, total = raw.total - used })
    return used
}

/// The sum of the totals of quotes.
public function revenue(quotes: List<Quote>) -> Int64
effects { pure }
ensures { result == sum q in quotes { q.value.total } }
{
    var total = 0
    for q in quotes {
        total += q.value.total
    }
    return total
}

/// cents as an amount with two decimals, `12.05`; a negative amount gets a
/// leading `-`.
public function format_money(cents: Int64) -> Text
effects { pure }
requires { cents >= -1000000000000 && cents <= 1000000000000 }
{
    let whole = if cents < 0 { -cents } else { cents }
    let sign = if cents < 0 { "-" } else { "" }
    let rest = whole % 100
    let padded = if rest < 10 { "0" + to_text(rest) } else { to_text(rest) }
    return sign + to_text(whole / 100) + "." + padded
}
