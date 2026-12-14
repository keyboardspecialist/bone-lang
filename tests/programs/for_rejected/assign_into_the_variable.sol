module programs.for_rejected.assign_into_the_variable

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for xs in [[a]] { xs[0] = 1 }
    return a
}
