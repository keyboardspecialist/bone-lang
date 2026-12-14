module programs.text_escapes_joined

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> }
{
    let quoted = "\"" + "quoted" + "\""
    let path = "C:\\temp\\" + "file"
    let columns = "a" + "\t" + "b"
    console.write(quoted + "\n" + path + "\n" + columns + "\n")
    console.write("carriage\r\n")
    var checks = 0
    // An escape is one character; a backslash followed by n is two.
    if length("\\" + "n") == 2 && length("\n") == 1 { checks += 1 }
    if "\\" + "n" != "\n" { checks += 2 }
    if length(quoted) == 8 && length(path) == 12 { checks += 4 }
    // Escapes order by their code points: tab < newline < carriage return < space < quote < backslash.
    if "\t" < "\n" && "\n" < "\r" && "\r" < " " && " " < "\"" && "\"" < "\\" { checks += 8 }
    return checks
}
