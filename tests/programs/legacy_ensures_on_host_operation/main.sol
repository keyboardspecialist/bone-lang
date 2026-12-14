module programs.legacy_ensures_on_host_operation

@entry
public function launch(arguments: List<Text>) -> Int64
effects { pure }
{
    return length(arguments)
}
