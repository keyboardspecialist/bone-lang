module programs.failure_traits_generics

enum ConvertError {
    below_zero(kelvin: Int64),
    too_large,
}

enum RangeError {
    out_of_range(index: Int64),
}

record Celsius {
    degrees: Int64,
}

trait Convert {
    function to_kelvin(self: Self) -> Int64 effects { fails<ConvertError> }
}

implementation Convert for Celsius {
    function to_kelvin(self: Self) -> Int64 effects { fails<ConvertError> } {
        let kelvin = self.degrees + 273
        if kelvin < 0 { fail ConvertError.below_zero(kelvin) }
        return kelvin
    }
}

implementation Convert for Int64 {
    function to_kelvin(self: Self) -> Int64 effects { fails<ConvertError> } {
        if self > 10000 { fail ConvertError.too_large }
        return self
    }
}

function total<T: Convert>(first: T, second: T) -> Int64 effects { fails<ConvertError> } {
    return try first.to_kelvin() + try second.to_kelvin()
}

function safe_total<T: Convert>(first: T, second: T) -> Int64 effects { pure } {
    return try total(first, second) recover {
        below_zero(kelvin) => kelvin
        too_large => 0 - 1
    }
}

function choose<T>(index: Int64, first: T, second: T) -> T effects { fails<RangeError> } {
    if index == 0 { return first }
    if index == 1 { return second }
    fail RangeError.out_of_range(index)
}

function chosen_kelvin<T: Convert>(index: Int64, first: T, second: T) -> Int64
effects { fails<RangeError>, fails<ConvertError> } {
    let picked = try choose(index, first, second)
    return try picked.to_kelvin()
}

/// The value main prints.
public function launch(mode: Int64, value: Int64) -> Int64
effects { fails<ConvertError>, fails<RangeError> } {
    if mode == 1 { return try total(Celsius { degrees = value }, Celsius { degrees = 10 }) }
    if mode == 2 { return safe_total(Celsius { degrees = 20 }, Celsius { degrees = value }) }
    if mode == 3 { return safe_total(value, 5) }
    if mode == 4 {
        return try chosen_kelvin(value, Celsius { degrees = 0 - 300 }, Celsius { degrees = 7 })
    }
    if mode == 5 {
        return try chosen_kelvin(value, 1, 20000) recover { out_of_range(index) => index * 100 }
    }
    let direct = Celsius { degrees = value }
    return try direct.to_kelvin() recover { ConvertError => 0 - 1 }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, value: Int64) -> Int64
effects { console.write<console>, fails<ConvertError>, fails<RangeError> } {
    console.write(to_text(try launch(mode, value)) + "\n")
    return 0
}
