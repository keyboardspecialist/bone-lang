module main

use shapes.shapes.Square

public function unit() -> Square effects { pure } {
    return Square { side = 1 }
}
