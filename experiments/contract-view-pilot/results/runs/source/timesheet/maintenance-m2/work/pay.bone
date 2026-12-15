module payroll.pay

use payroll.sheet.Entry
use payroll.sheet.minutes_by_day
use payroll.sheet.workers

/// One worker's pay for the week.
public record Payslip {
    worker: Text,
    regular_minutes: Int64,
    overtime_minutes: Int64,
    weekend_minutes: Int64,
    gross_cents: Int64,
}

/// Why a payroll cannot be computed.
public enum PayError {
    no_rate(worker: Text),
    bad_rate(worker: Text, cents: Int64),
}

/// The weekday minutes in a week paid at the regular rate; minutes beyond
/// them are overtime.
public function overtime_threshold() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 2400
}

/// The minutes on one weekday paid at the regular rate; a worker's minutes
/// on a weekday beyond them are overtime.
public function daily_overtime_threshold() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 600
}

/// The pay in cents for minutes of work at rate_cents an hour, with percent
/// of the rate paid (100 for the plain rate, 150 for time and a half).
public function pay_for(minutes: Int64, rate_cents: Int64, percent: Int64) -> Int64
effects { pure }
requires {
    minutes >= 0
    rate_cents >= 0
    percent >= 100
}
ensures { result >= 0 }
{
    return (minutes * rate_cents * percent + 3000) / 6000
}

/// worker's payslip at rate_cents an hour. A worker's minutes on one weekday
/// (days 1 to 5) beyond daily_overtime_threshold() are overtime; of the
/// remaining weekday minutes, those beyond overtime_threshold() in the week
/// are overtime as well. Overtime is paid at 150%; minutes on days 6 and 7
/// are weekend minutes, paid at 125%, and are never overtime.
public function payslip(entries: List<Entry>, worker: Text, rate_cents: Int64) -> Payslip
effects { pure }
requires { rate_cents > 0 }
ensures {
    result.worker == worker
    result.regular_minutes + result.overtime_minutes + result.weekend_minutes == sum entry in entries { if entry.worker == worker { entry.minutes } else { 0 } }
    result.regular_minutes <= overtime_threshold()
    result.overtime_minutes >= 0
    result.overtime_minutes == 0 || result.regular_minutes == overtime_threshold() || any (day, minutes) in minutes_by_day(entries, worker) { day <= 5 && minutes > daily_overtime_threshold() }
    result.gross_cents >= 0
}
{
    var weekday = 0
    var daily_overtime = 0
    var weekend = 0
    for (day, minutes) in minutes_by_day(entries, worker) {
        if day >= 6 {
            weekend += minutes
        } else if minutes > daily_overtime_threshold() {
            weekday += daily_overtime_threshold()
            daily_overtime += minutes - daily_overtime_threshold()
        } else {
            weekday += minutes
        }
    }
    var regular = weekday
    if regular > overtime_threshold() {
        regular = overtime_threshold()
    }
    let overtime = daily_overtime + weekday - regular
    let gross = pay_for(regular, rate_cents, 100) + pay_for(overtime, rate_cents, 150) + pay_for(weekend, rate_cents, 125)
    return Payslip {
        worker = worker,
        regular_minutes = regular,
        overtime_minutes = overtime,
        weekend_minutes = weekend,
        gross_cents = gross,
    }
}

/// A payslip for every worker in entries, in the order the workers first
/// appear, each at their hourly rate in cents from rates.
public function payroll(entries: List<Entry>, rates: Map<Text, Int64>) -> List<Payslip>
effects { fails<PayError> }
ensures { length(result) == length(workers(entries)) }
fails {
    no_rate(_)
    bad_rate(_, _)
}
{
    var slips: List<Payslip> = []
    for worker in workers(entries) {
        let rate = match get(rates, worker) {
            some(cents) => cents
            none => {
                fail PayError.no_rate(worker)
            }
        }
        if rate <= 0 {
            fail PayError.bad_rate(worker, rate)
        }
        slips += [payslip(entries, worker, rate)]
    }
    return slips
}

/// What the whole payroll costs, in cents.
public function total_cost(slips: List<Payslip>) -> Int64
effects { pure }
ensures { result == sum slip in slips { slip.gross_cents } }
{
    var total = 0
    for slip in slips {
        total += slip.gross_cents
    }
    return total
}
