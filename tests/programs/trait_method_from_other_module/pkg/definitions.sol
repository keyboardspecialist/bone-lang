module programs.trait_method_from_other_module.definitions

public trait Counter {
    function read(self: borrow Self) -> Int64 effects { pure }
}

implementation Counter for Int64 {
    function read(self: borrow Self) -> Int64 effects { pure } { return self }
}
