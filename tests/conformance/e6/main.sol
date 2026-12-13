module conformance.main

use conformance.core.compute
use conformance.core.fail_runtime
use conformance.core.increment_option
use conformance.core.increment_checked

capability Console {
    function write(value: Text) -> ()
    effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64
    effects { process.arguments.count<Self> }

    function get(index: Int64) -> Option<Text>
    effects { process.arguments.get<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text>
    effects { configuration.read<Self> }
}

test "contracted ownership core" try compute(4, false) == 9

test "typed error path" {
    let code = try compute(4, true) recover {
        invalid => 0 - 1
    }
    code == 0 - 1
}

test "option propagation" {
    increment_option(Option.some(4)) == Option.some(5)
    && increment_option(Option.none) == Option.none
}

test "failure propagation" {
    let kept = try increment_checked(4, false) recover {
        invalid => 0
    }
    let stopped = try increment_checked(4, true) recover {
        invalid => 0 - 1
    }
    kept == 10 && stopped == 0 - 1
}

@entry
public function launch(
    console: capability Console,
    arguments: capability Arguments,
    configuration: capability Configuration,
) -> Int64
effects {
    configuration.read<configuration>
    console.write<console>
    panic
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    let mode = configuration.read("mode")
    if mode == Option.some("panic") {
        fail_runtime()
        return 1
    } else {
        let first = arguments.get(0)
        let count = arguments.count()
        let result = try compute(4, false) recover {
            invalid => 0
        }
        if mode == Option.some("e6")
        && first == Option.some("fixture")
        && count == 1
        && result == 9
        {
            console.write("E6 ok\n")
            return 0
        } else {
            console.write("E6 failed\n")
            return 1
        }
    }
}
