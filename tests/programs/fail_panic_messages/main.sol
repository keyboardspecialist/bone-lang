module programs.fail_panic_messages

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    if a == 0 { panic "" } else { () }
    if a == 1 { panic "tab\tquote\"backslash\\" } else { () }
    if a == 2 { panic "line one\nline two" } else { () }
    if a == 3 { panic "café ☃ 😀" } else { () }
    if a == 4 { panic "%s %d %% not a format" } else { () }
    return b
}
