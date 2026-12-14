module programs.refined_fails_validated_input

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

enum InputError {
    missing(position: Int64),
    not_a_number(text: Text),
    out_of_range(field: Text, value: Int64),
}

type Guests = refined Int64 where self >= 1 && self <= 8 fails InputError.out_of_range("guests", self)
type Nights = refined Int64 where self >= 1 && self <= 30 fails InputError.out_of_range("nights", self)
type Guest = refined Text where length(self) >= 2 fails InputError.not_a_number(self)

record Reservation {
    name: Guest,
    guests: Guests,
    nights: Nights,
}

function text_at(arguments: borrow capability Arguments, position: Int64) -> Text
effects { process.arguments.get<arguments>, fails<InputError> }
{
    return match arguments.get(position) {
        some(text) => text
        none => { fail InputError.missing(position) }
    }
}

function number_at(arguments: borrow capability Arguments, position: Int64) -> Int64
effects { process.arguments.get<arguments>, fails<InputError> }
{
    let text = try text_at(arguments, position)
    return match to_int(text) {
        some(value) => value
        none => { fail InputError.not_a_number(text) }
    }
}

// Every field is validated by its refined type; any failure propagates.
function read(arguments: borrow capability Arguments) -> Reservation
effects { process.arguments.get<arguments>, fails<InputError> }
{
    return Reservation {
        name = try Guest(try text_at(arguments, 0)),
        guests = try Guests(try number_at(arguments, 1)),
        nights = try Nights(try number_at(arguments, 2)),
    }
}

function explain(error: InputError) -> Text effects { pure } {
    return match error {
        missing(position) => "argument " + to_text(position) + " is missing"
        not_a_number(text) => "\"" + text + "\" is not usable"
        out_of_range(field, value) => field + " cannot be " + to_text(value)
    }
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects { console.write<console>, process.arguments.get<arguments> }
{
    let reservation = try read(arguments) recover {
        error: InputError => {
            console.write("rejected: " + explain(error) + "\n")
            // A second attempt with a fallback: a try inside a recover arm.
            let nights = try Nights(try number_at(arguments, 2) recover { InputError => 1 }) recover {
                out_of_range(field, value) => Nights(30)
                InputError => Nights(1)
            }
            return nights.value
        }
    }
    let total = reservation.guests.value * reservation.nights.value
    console.write(reservation.name.value + ": " + to_text(reservation.guests.value) + " guests, "
        + to_text(reservation.nights.value) + " nights, " + to_text(total) + " guest nights\n")
    return 0
}
