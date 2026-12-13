module programs.test_declarations_package.helper

public function triple(value: Int64) -> Int64 effects { pure } {
    return value * 3
}

test "helper file" triple(0) == 0

test "helper failure" triple(4611686018427387904) == 0
