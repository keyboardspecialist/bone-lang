module contracts.layout

public record   Point{
  x: Int64,
        y: Int64,
}



public function   shift( point: Point,dx: Int64 )->Point
effects {pure}
ensures { result.x == point.x + dx }   
{
    return Point { x = point.x + dx, y = point.y }
}
