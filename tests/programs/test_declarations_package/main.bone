module programs.test_declarations_package.main

use programs.test_declarations_package.helper.triple

@entry
public function launch() -> Int64 effects { pure } {
    return triple(14)
}

test "uses helper" triple(2) == 6
