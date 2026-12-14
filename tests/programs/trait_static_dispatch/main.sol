module programs.trait_static_dispatch

record Rectangle {
    width: Int64,
    height: Int64,
}

record Circle {
    radius: Int64,
}

trait Shape {
    function area(self: Self) -> Int64 effects { pure }
    function scaled_area(self: Self, factor: Int64) -> Int64 effects { pure }
    function name(self: Self) -> Text effects { pure }
}

implementation Shape for Rectangle {
    function area(self: Self) -> Int64 effects { pure } {
        return self.width * self.height
    }

    function scaled_area(self: Self, factor: Int64) -> Int64 effects { pure } {
        return self.width * factor * self.height * factor
    }

    function name(self: Self) -> Text effects { pure } { return "rectangle" }
}

implementation Shape for Circle {
    function area(self: Self) -> Int64 effects { pure } {
        return 3 * self.radius * self.radius
    }

    function scaled_area(self: Self, factor: Int64) -> Int64 effects { pure } {
        let scaled = Circle { radius = self.radius * factor }
        return scaled.area()
    }

    function name(self: Self) -> Text effects { pure } { return "circle" }
}

implementation Shape for Int64 {
    function area(self: Self) -> Int64 effects { pure } {
        return self
    }

    function scaled_area(self: Self, factor: Int64) -> Int64 effects { pure } {
        return self * factor
    }

    function name(self: Self) -> Text effects { pure } { return "number" }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let rectangle = Rectangle { width = a, height = b }
    let circle = Circle { radius = a }
    var result = rectangle.scaled_area(2) * 10000 + circle.scaled_area(b) * 10 + a.scaled_area(b)
    if rectangle.name() == "rectangle" && circle.name() == "circle" && a.name() == "number" {
        result += rectangle.area() * 1000000
    }
    return result
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
