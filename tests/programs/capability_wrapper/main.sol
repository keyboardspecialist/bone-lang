module programs.capability_wrapper

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Logger derives_from sink: capability Console {
    function info(message: Text) -> () effects { console.write<Self> } {
        sink.write("[info] ")
        sink.write(message)
        sink.write("\n")
    }

    function dots(times: Int64) -> Int64 effects { console.write<Self> } {
        var index = 0
        while index < times decreases { times - index } {
            sink.write(".")
            index += 1
        }
        sink.write("\n")
        return index
    }
}

capability Audit derives_from logger: capability Logger {
    function note(message: Text) -> () effects { console.write<Self> } {
        logger.info("audit")
        logger.info(message)
    }
}

function wrap(console: capability Console) -> capability Logger
authority { result derives_from console } {
    return Logger { sink = console }
}

function announce(logger: borrow capability Logger) -> Int64 effects { console.write<logger> } {
    logger.info("from helper")
    return logger.dots(3)
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> } {
    console.write("direct\n")
    let logger = wrap(console)
    logger.info("starting")
    let dots = announce(logger)
    let audit = Audit { logger = logger }
    audit.note("nested wrapper")
    return dots
}
