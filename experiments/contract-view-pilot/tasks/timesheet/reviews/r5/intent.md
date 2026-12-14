`pay_for` multiplies minutes, rate and percent, which could overflow for
absurd inputs. Add preconditions that rule the overflow out. No payslip that
can be computed today may stop working.
