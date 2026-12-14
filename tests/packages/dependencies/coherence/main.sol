module main

use lib.shapes.Area

implementation Area for Int64 {
    function area(self: Self) -> Int64 effects { pure } {
        return self
    }
}
