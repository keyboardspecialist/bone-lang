module hidden.main
use hidden.shapes.Secret

function reveal(secret: Secret) -> Int64 effects { pure } {
    return secret.value
}

@entry
public function launch() -> Int64 effects { pure } {
    return 0
}
