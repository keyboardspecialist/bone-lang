module dispatch.change_tests

use dispatch.cli.InputError
use dispatch.cli.parse_parcel
use dispatch.cli.parse_request
use dispatch.cli.parse_vehicle
use dispatch.cli.Request
use dispatch.fleet.Vehicle
use dispatch.parcels.Parcel
use dispatch.time.window

test "an inverted shift is reported at its end time" {
    try parse_vehicle(["x", "v1", "van", "800", "3000", "40", "1200", "1100", "35", "900"], 1) recover {
        v: Vehicle => false
        bad_time(position, text) => position == 8 && text == "1100"
        InputError => false
    }
}

test "an inverted parcel window is reported at its end time" {
    try parse_parcel(["p1", "10", "20", "1500", "4", "standard", "1400", "1400"], 0, "o1") recover {
        p: (Parcel, Int64) => false
        bad_time(position, text) => position == 8 && text == "1400"
        InputError => false
    }
}

test "a bad clock time is reported where it is" {
    let start = try parse_parcel(["p1", "10", "20", "1500", "4", "standard", "9h00", "1400"], 0, "o1") recover {
        p: (Parcel, Int64) => false
        bad_time(position, text) => position == 7 && text == "9h00"
        InputError => false
    }
    let end = try parse_vehicle(["v1", "van", "800", "3000", "40", "800", "2500", "35", "900"], 0) recover {
        v: Vehicle => false
        bad_time(position, text) => position == 7 && text == "2500"
        InputError => false
    }
    start && end
}

test "inverted windows inside a request keep their word positions" {
    try parse_request(["depot", "1", "1", "order", "o1", "c", "parcel", "p1", "10", "20", "1500", "4", "standard", "1400", "900"]) recover {
        r: Request => false
        bad_time(position, text) => position == 15 && text == "900"
        InputError => false
    }
}

test "flags in either order, repeated, or none" {
    let both = try parse_parcel(["p1", "10", "20", "1500", "4", "express", "900", "1000", "signature", "fragile", "signature", "show"], 0, "o1")
    let none = try parse_parcel(["p1", "10", "20", "1500", "4", "express", "900", "1000"], 0, "o1")
    let one = try parse_parcel(["p1", "10", "20", "1500", "4", "express", "900", "1000", "fragile"], 0, "o1")
    both.1 == 11 && both.0.fragile && both.0.signature && none.1 == 8 && !none.0.fragile && !none.0.signature && one.1 == 9 && one.0.fragile && !one.0.signature && none.0.window == window(540, 600)
}
