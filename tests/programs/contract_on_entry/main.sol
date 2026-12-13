module programs.contract_on_entry

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure }
requires { a >= 0 }
ensures { result >= 0 && result <= old(a) }
{
    return a - b
}
