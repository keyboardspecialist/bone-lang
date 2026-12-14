module programs.legacy_entry_lookalike_console_rejected

capability Console { function write(value: Text) -> () effects { console.write<Self> } }
capability Configuration { function read(key: Text) -> Option<Text> effects { configuration.read<Self> } }
/* Same call spelling, effect, argument, and result as the approved row, but a
 * distinct capability identity.  It is a real fifth host requirement. */
capability ConsoleLookalike { function write(value: Text) -> () effects { console.write<Self> } }

@entry
public function launch(console: capability Console, arguments: List<Text>,
    configuration: capability Configuration, lookalike: capability ConsoleLookalike) -> ()
effects { console.write<console>
    configuration.read<configuration>
    console.write<lookalike> }
{
    console.write("approved")
    length(arguments)
    get(arguments, 0)
    configuration.read("p34")
    lookalike.write("forged")
}
