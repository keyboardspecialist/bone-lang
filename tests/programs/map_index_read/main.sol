module programs.map_index_read

function setting(configuration: borrow capability Configuration, key: Text) -> Text
effects { configuration.read<configuration> }
{
    return match configuration.read(key) {
        some(text) => text
        none => ""
    }
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    let stock = ["apple": 3, "pear": 0, "": 9]
    let wanted = setting(configuration, "fruit")
    console.write("looking up '" + wanted + "'\n")
    let found = stock[wanted]
    console.write("found " + to_text(found) + "\n")
    let lengths = [5: "five", 4: "four"]
    console.write(lengths[length(wanted)] + "\n")
}
