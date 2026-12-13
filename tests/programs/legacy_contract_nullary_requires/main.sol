module programs.legacy_contract_nullary_requires
@entry
public function launch() -> Int64 effects { pure } requires { (if true == !false { 2 } else { 3 }) < 3 } { return 42 }
