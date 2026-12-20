#include "bone/diagnostic.h"
#include "bone/formatter.h"
#include "bone/source.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

static bool format_text(
    const char *text,
    BoneFormatted *formatted,
    BoneDiagnostics *diagnostics
) {
    BoneSource source;
    if (!bone_source_from_text(&source, "formatter.bone", text)) return false;
    bool result = bone_format_source(&source, formatted, diagnostics);
    bone_source_free(&source);
    return result;
}

static void check_output(const BoneFormatted *formatted, const char *expected) {
    size_t expected_length = strlen(expected);
    bool equal = formatted->length == expected_length
        && memcmp(formatted->text, expected, expected_length) == 0;
    CHECK(equal);
    if (!equal) {
        fprintf(
            stderr,
            "expected (%zu bytes):\n---\n%s---\nactual (%zu bytes):\n---\n%s---\n",
            expected_length,
            expected,
            formatted->length,
            formatted->text
        );
    }
}

static void check_second_pass(const BoneFormatted *first) {
    BoneFormatted second;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&second);
    bone_diagnostics_init(&diagnostics);

    CHECK(format_text(first->text, &second, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(second.length == first->length);
    if (second.length == first->length) {
        CHECK(memcmp(second.text, first->text, first->length) == 0);
    }

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&second);
}

static void test_golden_formatting(void) {
    static const char source_text[] =
        "\tmodule\t demo.main  \r\n"
        "\r\n\r\n"
        "use\tcore.Text \r\n"
        "\r\n\r\n\r\n"
        "record\tBox<T>\t{\r\n"
        "\tvalue\t:\tT\t,   \r\n"
        "}\t\r\n"
        "\r\n"
        "function\tcompute<T>(value:T,limit:T,ready:Bool)->T effects { pure } {\r\n"
        "\tlet\tcombined=value+-value*2\t  \r\n"
        "\tlet\tchosen=identity<T>(combined)\r\n"
        "\treturn\tif\t!ready||chosen < limit\t{\r\n"
        "\t\tidentity<T>(chosen)\r\n"
        "\t}\telse\t{\r\n"
        "\t\t-chosen\r\n"
        "\t}\r\n"
        "}\t  ";
    static const char expected[] =
        "module demo.main\n"
        "\n"
        "use core.Text\n"
        "\n"
        "record Box<T> {\n"
        "    value: T,\n"
        "}\n"
        "\n"
        "function compute<T>(value: T, limit: T, ready: Bool) -> T effects { pure } {\n"
        "    let combined = value + -value * 2\n"
        "    let chosen = identity<T>(combined)\n"
        "    return if !ready || chosen < limit {\n"
        "        identity<T>(chosen)\n"
        "    } else {\n"
        "        -chosen\n"
        "    }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);

    CHECK(format_text(source_text, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_comments_and_preserved_bytes(void) {
    static const char source_text[] =
        "module bytes\n"
        "// Standalone LINE:  two spaces  \n"
        "/* Standalone BLOCK:\tA  B */\n"
        "function text()->Text {\n"
        "\t// nested line:\tkeep  bytes\n"
        "\treturn/* inline BLOCK:\tMiX  */\"a  b\\tC\"// inline LINE:\tTail  \n"
        "}\n";
    static const char expected[] =
        "module bytes\n"
        "// Standalone LINE:  two spaces  \n"
        "/* Standalone BLOCK:\tA  B */\n"
        "function text() -> Text {\n"
        "    // nested line:\tkeep  bytes\n"
        "    return /* inline BLOCK:\tMiX  */ \"a  b\\tC\" // inline LINE:\tTail  \n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);

    CHECK(format_text(source_text, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    CHECK(strstr(formatted.text, "// Standalone LINE:  two spaces  ") != NULL);
    CHECK(strstr(formatted.text, "/* Standalone BLOCK:\tA  B */") != NULL);
    CHECK(strstr(formatted.text, "/* inline BLOCK:\tMiX  */") != NULL);
    CHECK(strstr(formatted.text, "\"a  b\\tC\"") != NULL);
    CHECK(strstr(formatted.text, "// inline LINE:\tTail  ") != NULL);
    check_second_pass(&formatted);

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_final_line_comment_preserves_trailing_spaces(void) {
    static const char source_text[] = "module eof_comment\n// exact trailing bytes   ";
    static const char expected[] = "module eof_comment\n// exact trailing bytes   \n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);

    CHECK(format_text(source_text, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_angle_canonicality(void) {
    static const char compact[] =
        "module angles\n"
        "record Pair<T,U> { value: Outer<Pair<T,U>>, }\n"
        "function identity<T>(value:T)->T effects { pure } { return value }\n"
        "capability Clock { function read()->Int64 effects { clock.read<Self> } }\n"
        "capability Provider { function read()->Int64 effects { pure } }\n"
        "function sample<T,effects E>(left:Int64,right:Int64,clock:capability Clock,provider:capability Provider,pair:Pair/* type */<T,Pair<T,Int64>/* nested */>)->Bool effects { clock.read<clock> } {\n"
        "let value=identity<Pair<T,Int64>>(pair)\n"
        "let compared=left/* lhs */</* rhs */right&&right>left\n"
        "return compared\n"
        "}\n";
    static const char spaced[] =
        "module angles\n"
        "record Pair < T , U > { value : Outer < Pair < T , U > > , }\n"
        "function identity < T > ( value : T ) -> T effects { pure } { return value }\n"
        "capability Clock { function read ( ) -> Int64 effects { clock.read < Self > } }\n"
        "capability Provider { function read ( ) -> Int64 effects { pure } }\n"
        "function sample < T , effects E > ( left : Int64 , right : Int64 , clock : capability Clock , provider : capability Provider , pair : Pair /* type */ < T , Pair < T , Int64 > /* nested */ > ) -> Bool effects { clock.read < clock > } {\n"
        "let value = identity < Pair < T , Int64 > > ( pair )\n"
        "let compared = left /* lhs */ < /* rhs */ right && right > left\n"
        "return compared\n"
        "}\n";
    static const char expected[] =
        "module angles\n"
        "record Pair<T, U> { value: Outer<Pair<T, U>> }\n"
        "function identity<T>(value: T) -> T effects { pure } { return value }\n"
        "capability Clock { function read() -> Int64 effects { clock.read<Self> } }\n"
        "capability Provider { function read() -> Int64 effects { pure } }\n"
        "function sample<T, effects E>(left: Int64, right: Int64, clock: capability Clock, provider: capability Provider, pair: Pair /* type */ <T, Pair<T, Int64> /* nested */ >) -> Bool effects { clock.read<clock> } {\n"
        "    let value = identity<Pair<T, Int64>>(pair)\n"
        "    let compared = left /* lhs */ < /* rhs */ right && right > left\n"
        "    return compared\n"
        "}\n";
    BoneFormatted first;
    BoneFormatted second;
    BoneDiagnostics first_diagnostics;
    BoneDiagnostics second_diagnostics;
    bone_formatted_init(&first);
    bone_formatted_init(&second);
    bone_diagnostics_init(&first_diagnostics);
    bone_diagnostics_init(&second_diagnostics);

    CHECK(format_text(compact, &first, &first_diagnostics));
    CHECK(format_text(spaced, &second, &second_diagnostics));
    CHECK(!bone_diagnostics_has_errors(&first_diagnostics));
    CHECK(!bone_diagnostics_has_errors(&second_diagnostics));
    check_output(&first, expected);
    check_output(&second, expected);
    check_second_pass(&first);

    bone_diagnostics_free(&first_diagnostics);
    bone_diagnostics_free(&second_diagnostics);
    bone_formatted_free(&first);
    bone_formatted_free(&second);
}

static void test_blank_line_collapse_and_final_newline(void) {
    static const char source_text[] =
        "module blanks\n\n\n\nrecord Empty {}\n\n\n\n\nfunction empty()->Int64{return 0}   \t";
    static const char expected[] =
        "module blanks\n\nrecord Empty {}\n\nfunction empty() -> Int64 { return 0 }\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);

    CHECK(format_text(source_text, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    CHECK(formatted.length > 0 && formatted.text[formatted.length - 1] == '\n');
    CHECK(formatted.length < 2 || formatted.text[formatted.length - 2] != '\n');
    check_second_pass(&formatted);

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void check_formats_to(const char *source, const char *expected);

static void test_continuation_indentation(void) {
    static const char source_text[] =
        "module continuation\n"
        "function choose(\n"
        "left:Int64,\n"
        "right:Int64,\n"
        ")->Int64 effects { pure } {\n"
        "return left\n"
        "}\n";
    static const char expected[] =
        "module continuation\n"
        "function choose(\n"
        "    left: Int64,\n"
        "    right: Int64,\n"
        ") -> Int64 effects { pure } {\n"
        "    return left\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source_text, &formatted, &diagnostics));
    check_output(&formatted, expected);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);

    /* A line that begins with a binary operator, or follows a line that ends
       with one, continues an expression and is indented once more; what its
       brackets enclose is indented from it, and their closing line returns
       to it. Inside a bracket whose contents begin on its own line, the
       bracket's level is enough. A unary `-` or `!` begins no continuation. */
    check_formats_to(
        "module continuation\n"
        "function map<T, U>(list: List<T>, transform: function(T) -> U effects { pure })\n"
        "-> List<U>\n"
        "effects { pure }\n"
        "ensures { length(result) == length(list)\n"
        "&& true }\n"
        "{\n"
        "return []\n"
        "}\n"
        "function f(a: Int64, b: Int64) -> Bool {\n"
        "let total = a +\n"
        "b\n"
        "let sum = g(a + b\n"
        "+ total)\n"
        "// a comment\n"
        "let ok = total == 1\n"
        "&& g(\n"
        "a,\n"
        ")\n"
        "|| b > 0\n"
        "if ok\n"
        "&& b < 0 {\n"
        "return false\n"
        "}\n"
        "return match a {\n"
        "-1 => false\n"
        "_ => !ok\n"
        "}\n"
        "}\n",
        "module continuation\n"
        "function map<T, U>(list: List<T>, transform: function(T) -> U effects { pure })\n"
        "    -> List<U>\n"
        "effects { pure }\n"
        "ensures { length(result) == length(list)\n"
        "    && true }\n"
        "{\n"
        "    return []\n"
        "}\n"
        "function f(a: Int64, b: Int64) -> Bool {\n"
        "    let total = a +\n"
        "        b\n"
        "    let sum = g(a + b\n"
        "        + total)\n"
        "    // a comment\n"
        "    let ok = total == 1\n"
        "        && g(\n"
        "            a,\n"
        "        )\n"
        "        || b > 0\n"
        "    if ok\n"
        "        && b < 0 {\n"
        "            return false\n"
        "        }\n"
        "    return match a {\n"
        "        -1 => false\n"
        "        _ => !ok\n"
        "    }\n"
        "}\n");
}

/* A raw text literal's bytes are its value: lines inside it keep their
   indentation and trailing spaces, whatever the code around it does. */
static void test_raw_text_is_kept(void) {
    check_formats_to(
        "module raw\n"
        "function f(x: Bool) -> Text effects { pure } {\n"
        "if x {\n"
        "return \"a\" +\n"
        "R\"--(\n"
        "  two  \n"
        "\tthree)--\" +R\"(\\n)\"\n"
        "}\n"
        "return R\"()\"+[ 'a' ]\n"
        "}\n",
        "module raw\n"
        "function f(x: Bool) -> Text effects { pure } {\n"
        "    if x {\n"
        "        return \"a\" +\n"
        "            R\"--(\n"
        "  two  \n"
        "\tthree)--\" + R\"(\\n)\"\n"
        "    }\n"
        "    return R\"()\" + ['a']\n"
        "}\n");
}

static void test_malformed_source_preserves_output(void) {
    static const char malformed[] =
        "module broken\nrecord Missing { value: Int64\n";
    static const char sentinel[] = "preexisting output\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);

    formatted.capacity = sizeof(sentinel) + 16;
    formatted.text = malloc(formatted.capacity);
    CHECK(formatted.text != NULL);
    if (formatted.text != NULL) {
        memcpy(formatted.text, sentinel, sizeof(sentinel));
        formatted.length = sizeof(sentinel) - 1;
        char *original_text = formatted.text;
        size_t original_capacity = formatted.capacity;

        CHECK(!format_text(malformed, &formatted, &diagnostics));
        CHECK(bone_diagnostics_has_errors(&diagnostics));
        CHECK(formatted.text == original_text);
        CHECK(formatted.length == sizeof(sentinel) - 1);
        CHECK(formatted.capacity == original_capacity);
        CHECK(memcmp(formatted.text, sentinel, sizeof(sentinel)) == 0);
    }

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_embedded_nul_is_rejected(void) {
    char text[] = "module nul\n// embedded\0byte\n";
    BoneSource source = {
        .path = "nul.bone",
        .text = text,
        .length = sizeof(text) - 1,
    };
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);

    CHECK(!bone_format_source(&source, &formatted, &diagnostics));
    CHECK(formatted.text == NULL);
    CHECK(diagnostics.count == 1);
    if (diagnostics.count == 1) {
        CHECK(strcmp(diagnostics.items[0].code, "BONE-LEX-001") == 0);
        CHECK(diagnostics.items[0].span.start == 22);
    }

    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_access_qualifiers(void) {
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(
        "module access\nfunction f(a:borrow Text,b:inout Text,"
        "c:function(borrow Text)->() effects { pure })->() effects { pure } { () }\n",
        &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    CHECK(strstr(formatted.text, "a: borrow Text") != NULL);
    CHECK(strstr(formatted.text, "b: inout Text") != NULL);
    CHECK(strstr(formatted.text, "function(borrow Text)") != NULL);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_projected_mutation_formatting(void) {
    static const char source[] =
        "module mutation\nfunction f()->Int64{\nvar pending:Int64=0\nvar value=1\n"
        "value+=2\nvalue-=3\nvalue*=4\nvalue/=5\nvalue%=6\nreturn value}\n";
    static const char expected[] =
        "module mutation\n"
        "function f() -> Int64 {\n"
        "    var pending: Int64 = 0\n"
        "    var value = 1\n"
        "    value += 2\n"
        "    value -= 3\n"
        "    value *= 4\n"
        "    value /= 5\n"
        "    value %= 6\n"
        "    return value }\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_loop_formatting(void) {
    static const char source[] =
        "module loops\nfunction run(ready:Bool)->(){\n"
        "while ready invariant{ready,\nready==true}decreases{1}{\ncontinue\n}\n"
        "loop invariant{ready}{\nwhile ready{break}\nbreak\n}\n}\n";
    static const char expected[] =
        "module loops\n"
        "function run(ready: Bool) -> () {\n"
        "    while ready invariant { ready,\n"
        "        ready == true } decreases { 1 } {\n"
        "        continue\n"
        "    }\n"
        "    loop invariant { ready } {\n"
        "        while ready { break }\n"
        "        break\n"
        "    }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_construct_golden_formatting(void) {
    static const char source_text[] =
        "module constructs\n"
        "record Pair{left:Int64,right:Int64}\n"
        "enum Choice{yes(value:Int64),no}\n"
        "function update(value:Option<Int64>,choice:Choice)->Option<Int64> "
        "ensures{result==old(result)}{\n"
        "var current=0\n"
        "current=try read(value)recover{_=>0}\n"
        "let pair=Pair{left=current,right=1}\n"
        "return match choice{\n"
        "yes(item)=>some(pair.left+item)\n"
        "no=>none()\n"
        "_=>none()\n"
        "}\n"
        "}\n"
        "test \"boolean patterns\" match true{true=>true, false=>false}\n";
    static const char expected[] =
        "module constructs\n"
        "record Pair { left: Int64, right: Int64 }\n"
        "enum Choice { yes(value: Int64), no }\n"
        "function update(value: Option<Int64>, choice: Choice) -> Option<Int64> "
        "ensures { result == old(result) } {\n"
        "    var current = 0\n"
        "    current = try read(value) recover { _ => 0 }\n"
        "    let pair = Pair { left = current, right = 1 }\n"
        "    return match choice {\n"
        "        yes(item) => some(pair.left + item)\n"
        "        no => none()\n"
        "        _ => none()\n"
        "    }\n"
        "}\n"
        "test \"boolean patterns\" match true { true => true, false => false }\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source_text, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_failure_statement_formatting(void) {
    static const char source[] =
        "module failures\nfunction guard(ready:Bool)->(){\n"
        "panic\"bad\"\nunreachable\n"
        "require ready else{panic\"required\"}\n}\n";
    static const char expected[] =
        "module failures\n"
        "function guard(ready: Bool) -> () {\n"
        "    panic \"bad\"\n"
        "    unreachable\n"
        "    require ready else { panic \"required\" }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_failure_effect_formatting(void) {
    static const char source[] =
        "module failing\nenum E{a(n:Int64),b}\n"
        "function f(x:inout Int64,y:Int64)->Int64 effects{fails<E>,fails<Int64>}\n"
        "requires{y>0}\nfails{\nE.a(y)when y>5\nb\n3 when y==3\nInt64\n}\n{\n"
        "if y==4{fail E.b}\nif y==2{fail 2}\nx+=y\nreturn x\n}\n"
        "function g(y:Int64)->Int64 effects{fails<Int64>}{\nvar x=0\n"
        "let v=try f(x,y)recover{\na(n)=>n\nb=>{return 0}\n}\n"
        "return v+try f(x,y)recover{a(n)if n>2=>1,E=>2}\n}\n";
    static const char expected[] =
        "module failing\n"
        "enum E { a(n: Int64), b }\n"
        "function f(x: inout Int64, y: Int64) -> Int64 effects { fails<E>, fails<Int64> }\n"
        "requires { y > 0 }\n"
        "fails {\n"
        "    E.a(y) when y > 5\n"
        "    b\n"
        "    3 when y == 3\n"
        "    Int64\n"
        "}\n"
        "{\n"
        "    if y == 4 { fail E.b }\n"
        "    if y == 2 { fail 2 }\n"
        "    x += y\n"
        "    return x\n"
        "}\n"
        "function g(y: Int64) -> Int64 effects { fails<Int64> } {\n"
        "    var x = 0\n"
        "    let v = try f(x, y) recover {\n"
        "        a(n) => n\n"
        "        b => { return 0 }\n"
        "    }\n"
        "    return v + try f(x, y) recover { a(n) if n > 2 => 1, E => 2 }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_tuple_formatting(void) {
    static const char source[] =
        "module tuples\nfunction project(value:(Int64,Bool,))->Int64{\n"
        "let pair=((value.0, value.1,),())\nreturn pair.0.0\n}\n";
    static const char expected[] =
        "module tuples\n"
        "function project(value: (Int64, Bool)) -> Int64 {\n"
        "    let pair = ((value.0, value.1), ())\n"
        "    return pair.0.0\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_nested_pattern_formatting(void) {
    static const char source[] =
        "module patterns\nfunction choose(value:Int64,ready:Bool)->Int64{\n"
        "return match value{\nsome((left,Pair{first,second=some(inner)},_)) "
        "if ready&&left==inner=>left\nPair{first=_,second}=>second\n}\n}\n";
    static const char expected[] =
        "module patterns\n"
        "function choose(value: Int64, ready: Bool) -> Int64 {\n"
        "    return match value {\n"
        "        some((left, Pair { first, second = some(inner) }, _)) "
        "if ready && left == inner => left\n"
        "        Pair { first = _, second } => second\n"
        "    }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_literal_pattern_formatting(void) {
    static const char source[] =
        "module patterns\nfunction choose(value:Int64,word:Text)->Int64{\n"
        "let found=word is\"add\"||value is - 1\n"
        "let first=[value][0]is 1\n"
        "return match(value,word){\n(- 1,\"a\")=>0,\n(1_000,_)=>1,\nsome(-2)=>2\n- 3=>3 - 1\n-4=>4\n}\n}\n";
    static const char expected[] =
        "module patterns\n"
        "function choose(value: Int64, word: Text) -> Int64 {\n"
        "    let found = word is \"add\" || value is -1\n"
        "    let first = [value][0] is 1\n"
        "    return match (value, word) {\n"
        "        (-1, \"a\") => 0,\n"
        "        (1_000, _) => 1,\n"
        "        some(-2) => 2\n"
        "        -3 => 3 - 1\n"
        "        -4 => 4\n"
        "    }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_alternative_and_range_pattern_formatting(void) {
    static const char source[] =
        "module m\nfunction f(p:(Int64,Int64))->Int64{\nreturn match p{\n"
        "(0,_)|(_,0)=>0,\n(1,_)\n|(_,1)=>1,\n(-3..0,2..- 1)=>3\n_=>2\n}\n}\n";
    static const char expected[] =
        "module m\n"
        "function f(p: (Int64, Int64)) -> Int64 {\n"
        "    return match p {\n"
        "        (0, _) | (_, 0) => 0,\n"
        "        (1, _)\n"
        "            | (_, 1) => 1,\n"
        "        (-3 .. 0, 2 .. -1) => 3\n"
        "        _ => 2\n"
        "    }\n"
        "}\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void test_keyword_and_parenthesis_spacing(void) {
    static const char source[] =
        "module spacing\nfunction pair(f:function(Int64)->Int64 effects{pure})->(Int64,Int64)effects{pure}{\n"
        "if(f(1)==2)==true{return(1,2)}\nwhile(f(0))==0{return(f(2),2)}\n"
        "require f(3)>0 else{return(0,0)}\nreturn(f(4),4)\n}\n"
        "function nothing()->()effects{pure}{let unit=f(())}\n";
    static const char expected[] =
        "module spacing\n"
        "function pair(f: function(Int64) -> Int64 effects { pure }) -> (Int64, Int64) "
        "effects { pure } {\n"
        "    if (f(1) == 2) == true { return (1, 2) }\n"
        "    while (f(0)) == 0 { return (f(2), 2) }\n"
        "    require f(3) > 0 else { return (0, 0) }\n"
        "    return (f(4), 4)\n"
        "}\n"
        "function nothing() -> () effects { pure } { let unit = f(()) }\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    check_output(&formatted, expected);
    check_second_pass(&formatted);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

static void check_formats_to(const char *source, const char *expected) {
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(format_text(source, &formatted, &diagnostics));
    CHECK(!bone_diagnostics_has_errors(&diagnostics));
    if (formatted.text != NULL) {
        check_output(&formatted, expected);
        check_second_pass(&formatted);
    }
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

/* Binding tests and a bare `return`. */
static void test_binding_test_and_bare_return_formatting(void) {
    check_formats_to(
        "module m\nfunction f(xs:List<Option<Int64>>)->(){\n"
        "if get(xs,0)is some(some(x))&&x>0{return}\n"
        "while get(xs,1) is some(y)decreases{1}{\nreturn\n}\n}\n",
        "module m\n"
        "function f(xs: List<Option<Int64>>) -> () {\n"
        "    if get(xs, 0) is some(some(x)) && x > 0 { return }\n"
        "    while get(xs, 1) is some(y) decreases { 1 } {\n"
        "        return\n"
        "    }\n"
        "}\n");
}

/* Every list kind, each closed on a later line than its last item. */
static const char multiline_lists[] =
    "module lists\n"
    "record Pair<L, R> {\n"
    "    left: L,\n"
    "    right: R,\n"
    "}\n"
    "enum Shape {\n"
    "    dot,\n"
    "    box(\n"
    "        width: Int64,\n"
    "        height: Int64,\n"
    "    ),\n"
    "}\n"
    "type Meters = distinct Int64\n"
    "capability Clock {\n"
    "    function read(\n"
    "        scale: Int64,\n"
    "    ) -> Int64 effects { clock.read<Self> }\n"
    "}\n"
    "trait Area {\n"
    "    function area(\n"
    "        self: Self,\n"
    "    ) -> Int64 effects { pure }\n"
    "}\n"
    "implementation Area for Shape {\n"
    "    function area(\n"
    "        self: Self,\n"
    "    ) -> Int64 effects { pure } { return 0 }\n"
    "}\n"
    "function apply(\n"
    "    f: function(\n"
    "        Int64,\n"
    "    ) -> Int64 effects { pure },\n"
    "    pair: (\n"
    "        Int64,\n"
    "        Pair<Int64, Int64>,\n"
    "    ),\n"
    "    clock: capability Clock,\n"
    ") -> Int64 effects { clock.read<clock> } {\n"
    "    let shape = Shape.box(\n"
    "        width = 1,\n"
    "        height = 2,\n"
    "    )\n"
    "    let made = Pair {\n"
    "        left = f(\n"
    "            1,\n"
    "        ),\n"
    "        right = Meters(\n"
    "            2,\n"
    "        ),\n"
    "    }\n"
    "    let tuple = (\n"
    "        clock.read(\n"
    "            1,\n"
    "        ),\n"
    "        shape.area(\n"
    "        ),\n"
    "        identity<Int64>(3),\n"
    "    )\n"
    "    return match pair {\n"
    "        (\n"
    "            first,\n"
    "            Pair {\n"
    "                left,\n"
    "                right = box(\n"
    "                    w,\n"
    "                    h,\n"
    "                ),\n"
    "            },\n"
    "        ) => first\n"
    "    }\n"
    "}\n";

static void test_trailing_comma_added_to_multiline_lists(void) {
    char source[sizeof(multiline_lists)];
    size_t length = 0;
    /* The same program without the trailing commas, which the formatter adds. */
    for (size_t index = 0; multiline_lists[index] != '\0'; ++index) {
        if (multiline_lists[index] == ',' && multiline_lists[index + 1] == '\n') {
            size_t next = index + 2;
            while (multiline_lists[next] == ' ') ++next;
            char closing = multiline_lists[next];
            if (closing == ')' || closing == '}' || closing == '>') continue;
        }
        source[length++] = multiline_lists[index];
    }
    source[length] = '\0';
    CHECK(length < sizeof(multiline_lists) - 1);
    check_formats_to(source, multiline_lists);
    check_formats_to(multiline_lists, multiline_lists);
    /* Generic parameters and type arguments; angle brackets do not indent. */
    check_formats_to(
        "module angles\nfunction pick<\nT,\nU\n>(value: Pair<\nT,\nU\n>) -> T {\n"
        "    return identity<\n    T\n    >(value.left)\n}\n",
        "module angles\nfunction pick<\nT,\nU,\n>(value: Pair<\n    T,\n    U,\n    >) -> T {\n"
        "    return identity<\n    T,\n    >(value.left)\n}\n"
    );
}

/* The names of an import group are sorted in byte order (so `UpperCamelCase`
   before `snake_case`); each takes the place of the one it replaces, so line
   breaks stay, and a multi-line group is indented and ends with a comma. */
static void test_import_groups(void) {
    check_formats_to(
        "module shop.main\n"
        "use bank.account.{ withdraw ,State,Account, can_withdraw, }\n"
        "use bank.ledger.Entry\n",
        "module shop.main\n"
        "use bank.account.{Account, State, can_withdraw, withdraw}\n"
        "use bank.ledger.Entry\n"
    );
    check_formats_to(
        "module shop.main\n"
        "use bank.account.{\n"
        "withdraw,\n"
        "Account, State,\n"
        "can_withdraw\n"
        "}\n",
        "module shop.main\n"
        "use bank.account.{\n"
        "    Account,\n"
        "    State, can_withdraw,\n"
        "    withdraw,\n"
        "}\n"
    );
    /* A group with a comment in it keeps the author's order. */
    check_formats_to(
        "module shop.main\nuse bank.account.{\n    withdraw, // the only write\n    Account,\n}\n",
        "module shop.main\nuse bank.account.{\n    withdraw, // the only write\n    Account,\n}\n"
    );
}

static void test_trailing_comma_removed_from_single_line_lists(void) {
    check_formats_to(
        "module single\n"
        "record Pair<L, R,> { left: L, right: R, }\n"
        "enum Shape { dot, box(width: Int64, height: Int64,), }\n"
        "function apply(f: function(Int64,) -> Int64 effects { pure }, "
        "pair: (Int64, Pair<Int64, Int64,>,),) -> Int64 {\n"
        "    let made = Pair { left = f(1,), right = Shape.box(width = 1, height = 2,), }\n"
        "    let tuple = (made.left, identity<Int64,>(3),)\n"
        "    return match pair { (first, Pair { left, right = box(w, h,), },) => first }\n"
        "}\n",
        "module single\n"
        "record Pair<L, R> { left: L, right: R }\n"
        "enum Shape { dot, box(width: Int64, height: Int64) }\n"
        "function apply(f: function(Int64) -> Int64 effects { pure }, "
        "pair: (Int64, Pair<Int64, Int64>)) -> Int64 {\n"
        "    let made = Pair { left = f(1), right = Shape.box(width = 1, height = 2) }\n"
        "    let tuple = (made.left, identity<Int64>(3))\n"
        "    return match pair { (first, Pair { left, right = box(w, h) }) => first }\n"
        "}\n"
    );
    /* A list whose last item ends a line but whose closing delimiter follows it. */
    check_formats_to(
        "module single\nfunction f(a: Int64, b: Int64) -> Int64 {\n"
        "    return g(a,\n        b,)\n}\n",
        "module single\nfunction f(a: Int64, b: Int64) -> Int64 {\n"
        "    return g(a,\n        b)\n}\n"
    );
}

static void test_trailing_comma_leaves_clause_commas_and_groups(void) {
    static const char source[] =
        "module clauses\n"
        "function f(x: Int64) -> Int64 effects { fails<Int64> }\n"
        "requires { x > 0,\n"
        "    x < 9,\n"
        "}\n"
        "ensures { result > 0, }\n"
        "fails { 3 when x == 3,\n"
        "}\n"
        "{\n"
        "    let grouped = (\n"
        "        x + 1\n"
        "    )\n"
        "    let typed: (\n"
        "        Int64\n"
        "    ) = grouped\n"
        "    while x > 0 invariant { x > 0,\n"
        "        x < 9 } { break }\n"
        "    return match x > 1 {\n"
        "        true => 2,\n"
        "        _ => try g(x) recover { _ => 0, },\n"
        "    }\n"
        "}\n";
    check_formats_to(source, source);
}

static void test_guard_and_typed_arm_formatting(void) {
    static const char source[] =
        "module guards\nenum E{a(n:Int64),b}\nrecord R{code:Int64}\n"
        "function f(x:Int64,y:Int64)->Int64 effects{fails<E>,fails<(Int64,Int64)>,fails<R>}\n"
        "fails{\nb\nE.a(0-x)when x<0\n(x,y)when x>y\nR{code=x}when x==7\n"
        "(E.b)when y==0,a(_)\n}\n{\nreturn x\n}\n"
        "function u(x:Int64)->() effects{fails<E>}{return ()}\n"
        "function g(x:Int64)->Bool{\n"
        "let first=try f(x,1)recover{\nwhole:E=>false\nv:Int64=>v>0\n"
        "pair:(Int64,Int64)=>true\n_:R=>false\n}\n"
        "let second=try u(x)recover{()=>true,a(n)=>n>0,b=>false}\n"
        "let third=try u(x)recover{\nnothing:()=>true\nother:E=>false\n}\n"
        "return first&&second&&third\n}\n";
    static const char expected[] =
        "module guards\n"
        "enum E { a(n: Int64), b }\n"
        "record R { code: Int64 }\n"
        "function f(x: Int64, y: Int64) -> Int64 "
        "effects { fails<E>, fails<(Int64, Int64)>, fails<R> }\n"
        "fails {\n"
        "    b\n"
        "    E.a(0 - x) when x < 0\n"
        "    (x, y) when x > y\n"
        "    R { code = x } when x == 7\n"
        "    (E.b) when y == 0, a(_)\n"
        "}\n"
        "{\n"
        "    return x\n"
        "}\n"
        "function u(x: Int64) -> () effects { fails<E> } { return () }\n"
        "function g(x: Int64) -> Bool {\n"
        "    let first = try f(x, 1) recover {\n"
        "        whole: E => false\n"
        "        v: Int64 => v > 0\n"
        "        pair: (Int64, Int64) => true\n"
        "        _: R => false\n"
        "    }\n"
        "    let second = try u(x) recover { () => true, a(n) => n > 0, b => false }\n"
        "    let third = try u(x) recover {\n"
        "        nothing: () => true\n"
        "        other: E => false\n"
        "    }\n"
        "    return first && second && third\n"
        "}\n";
    check_formats_to(source, expected);
    /* The canonical form is its own format. */
    check_formats_to(expected, expected);
}

static void test_trailing_comma_precedes_comments(void) {
    check_formats_to(
        "module comments\n"
        "record Pair {\n"
        "    left: Int64,\n"
        "    right: Int64 // last\n"
        "}\n"
        "function f() -> Pair {\n"
        "    return Pair {\n"
        "        left = 1,\n"
        "        right = 2 /* block */\n"
        "        // trailing note\n"
        "    }\n"
        "}\n"
        "function g(a: Int64, b: Int64 /* last */,) -> Int64 { return a }\n"
        "function h(a: Int64,\n"
        "    b: Int64 // misplaced comma follows\n"
        "    ,) -> Int64 { return a }\n",
        "module comments\n"
        "record Pair {\n"
        "    left: Int64,\n"
        "    right: Int64, // last\n"
        "}\n"
        "function f() -> Pair {\n"
        "    return Pair {\n"
        "        left = 1,\n"
        "        right = 2, /* block */\n"
        "        // trailing note\n"
        "    }\n"
        "}\n"
        "function g(a: Int64, b: Int64 /* last */ ) -> Int64 { return a }\n"
        "function h(a: Int64,\n"
        "    b: Int64, // misplaced comma follows\n"
        ") -> Int64 { return a }\n"
    );
}

static void test_trailing_comma_on_unparsed_source_is_untouched(void) {
    static const char malformed[] = "module broken\nrecord Pair {\n    left: Int64\n";
    BoneFormatted formatted;
    BoneDiagnostics diagnostics;
    bone_formatted_init(&formatted);
    bone_diagnostics_init(&diagnostics);
    CHECK(!format_text(malformed, &formatted, &diagnostics));
    CHECK(bone_diagnostics_has_errors(&diagnostics));
    CHECK(formatted.text == NULL);
    bone_diagnostics_free(&diagnostics);
    bone_formatted_free(&formatted);
}

/* Lists, maps, indexing, `for` and quantifiers in canonical form. */
/* Brackets opened on one line indent what follows them once, and the line
   that closes them returns to the indentation of the line that opened them. */
static void test_bracket_indentation(void) {
    check_formats_to(
        "module brackets\n"
        "record Point {\n"
        "    x: Int64,\n"
        "}\n"
        "function total(points: List<Point>) -> Int64 effects { pure } { return 0 }\n"
        "function sample() -> Int64 effects { pure } {\n"
        "return total([\n"
        "Point { x = 1 },\n"
        "Point {\n"
        "x = 2,\n"
        "},\n"
        "])\n"
        "}\n",
        "module brackets\n"
        "record Point {\n"
        "    x: Int64,\n"
        "}\n"
        "function total(points: List<Point>) -> Int64 effects { pure } { return 0 }\n"
        "function sample() -> Int64 effects { pure } {\n"
        "    return total([\n"
        "        Point { x = 1 },\n"
        "        Point {\n"
        "            x = 2,\n"
        "        },\n"
        "    ])\n"
        "}\n");
}

/* A lambda passed as an argument indents its body once, and the call's
   closing parenthesis returns to the line that opened it. */
static void test_lambda_formatting(void) {
    check_formats_to(
        "module lambdas\n"
        "function total(values: List<Int64>) -> Int64 effects { pure } {\n"
        "return fold(values, 0, function(sum:Int64, value:Int64)->Int64 {\n"
        "let doubled = value*2\n"
        "sum + doubled\n"
        "})\n"
        "}\n",
        "module lambdas\n"
        "function total(values: List<Int64>) -> Int64 effects { pure } {\n"
        "    return fold(values, 0, function(sum: Int64, value: Int64) -> Int64 {\n"
        "        let doubled = value * 2\n"
        "        sum + doubled\n"
        "    })\n"
        "}\n");
}

static void test_data_layer_formatting(void) {
    check_formats_to(
        "module   data\n"
        "function f(xs:List<Int64>,m:Map<Text,Int64>,a:Int64,b:Int64)->List<Int64>{\n"
        "let one=xs [0]\n"
        "let two=xs[a+1]\n"
        "let grid=[[a,b],[b,a]]\n"
        "let cell=grid [0] [1]\n"
        "let stock=[\"a\":1,\"b\":2]\n"
        "let none:Map<Text,Int64> =[ : ]\n"
        "let empty:List<Int64> =[ ]\n"
        "let many=[\n"
        "a,\n"
        "b\n"
        "]\n"
        "let entries=[\n"
        "\"a\":a,\n"
        "\"b\":b\n"
        "]\n"
        "var total=0\n"
        "for x in[a,b]{total+=x}\n"
        "for i in a..b{total+=i}\n"
        "for(k,v)in m{total+=v}\n"
        "for _ in 0..length(xs)-1{total+=1}\n"
        "let p=all x in xs{x>0}&&any x in xs{x==1}\n"
        "let c=count x in xs{x>0}+sum i in 0..length(xs){xs[i]}\n"
        "return[a,b]\n"
        "}\n",
        "module data\n"
        "function f(xs: List<Int64>, m: Map<Text, Int64>, a: Int64, b: Int64) -> List<Int64> {\n"
        "    let one = xs[0]\n"
        "    let two = xs[a + 1]\n"
        "    let grid = [[a, b], [b, a]]\n"
        "    let cell = grid[0][1]\n"
        "    let stock = [\"a\": 1, \"b\": 2]\n"
        "    let none: Map<Text, Int64> = [:]\n"
        "    let empty: List<Int64> = []\n"
        "    let many = [\n"
        "        a,\n"
        "        b,\n"
        "    ]\n"
        "    let entries = [\n"
        "        \"a\": a,\n"
        "        \"b\": b,\n"
        "    ]\n"
        "    var total = 0\n"
        "    for x in [a, b] { total += x }\n"
        "    for i in a .. b { total += i }\n"
        "    for (k, v) in m { total += v }\n"
        "    for _ in 0 .. length(xs) - 1 { total += 1 }\n"
        "    let p = all x in xs { x > 0 } && any x in xs { x == 1 }\n"
        "    let c = count x in xs { x > 0 } + sum i in 0 .. length(xs) { xs[i] }\n"
        "    return [a, b]\n"
        "}\n");
    /* An index follows what it indexes, also after a call, a field, or a
       unary operator; a `[` on a new line stays a list literal. */
    check_formats_to(
        "module places\n"
        "record Item { count: Int64 }\n"
        "function f(xs: List<Item>, ys: List<Int64>) -> Int64 {\n"
        "    let first = -ys [0]\n"
        "    let field = xs [0] . count\n"
        "    let called = g(ys) [1]\n"
        "    ys\n"
        "    [1, 2]\n"
        "    let ok = all x in ys {\n"
        "        x > 0\n"
        "    }\n"
        "    return first+field\n"
        "}\n",
        "module places\n"
        "record Item { count: Int64 }\n"
        "function f(xs: List<Item>, ys: List<Int64>) -> Int64 {\n"
        "    let first = -ys[0]\n"
        "    let field = xs[0].count\n"
        "    let called = g(ys)[1]\n"
        "    ys\n"
        "    [1, 2]\n"
        "    let ok = all x in ys {\n"
        "        x > 0\n"
        "    }\n"
        "    return first + field\n"
        "}\n");
    /* A `(` or `{` that begins a line begins a new statement, at the
       statement's indentation; a call and a record literal keep their
       bracket on the line of what they follow. */
    check_formats_to(
        "module places\n"
        "record Point { x: Int64, y: Int64 }\n"
        "function f(ys: Int64, y: Int64) -> (Int64, Int64) {\n"
        "    var x = g(ys)\n"
        "    let p = Point {  x = 1, y = 2 }\n"
        "    x = y\n"
        "        {\n"
        "    x += 1\n"
        "        }\n"
        "    ys\n"
        "      (1, 2)\n"
        "}\n",
        "module places\n"
        "record Point { x: Int64, y: Int64 }\n"
        "function f(ys: Int64, y: Int64) -> (Int64, Int64) {\n"
        "    var x = g(ys)\n"
        "    let p = Point { x = 1, y = 2 }\n"
        "    x = y\n"
        "    {\n"
        "        x += 1\n"
        "    }\n"
        "    ys\n"
        "    (1, 2)\n"
        "}\n");
    /* The `inout` marker before an argument and before a method call. */
    check_formats_to(
        "module markers\n"
        "function f(a: inout Int64, b: Int64) -> () effects { pure } { a += b }\n"
        "function g() -> Int64 {\n"
        "    var x = 1\n"
        "    f(  inout   x,2)\n"
        "    f(a=inout x, b = 3)\n"
        "    inout   x.bump()\n"
        "    return try  inout x.take(1)\n"
        "}\n",
        "module markers\n"
        "function f(a: inout Int64, b: Int64) -> () effects { pure } { a += b }\n"
        "function g() -> Int64 {\n"
        "    var x = 1\n"
        "    f(inout x, 2)\n"
        "    f(a = inout x, b = 3)\n"
        "    inout x.bump()\n"
        "    return try inout x.take(1)\n"
        "}\n");
    /* Canonical text is already formatted. */
    static const char canonical[] =
        "module canonical\n"
        "function f(xs: List<Int64>) -> Int64 {\n"
        "    var total = 0\n"
        "    for i in 0 .. length(xs) {\n"
        "        total += xs[i]\n"
        "    }\n"
        "    return total + count x in xs { x > 0 }\n"
        "}\n";
    check_formats_to(canonical, canonical);
    /* A quantifier's header is spelled as a `for` loop's, with a space
       before a tuple pattern, though its word is an identifier: `all(k)` is
       still a call. `panic` hugs its parenthesized message like a call. */
    check_formats_to(
        "module pairs\nfunction f(m: Map<Text, Int64>) -> Bool "
        "{ return all(k, v) in m { v > 0 } || count(k, _) in m { all(k) } > 1 }\n"
        "function g(m: Map<Text, Int64>) -> Int64 {\n"
        "    for(k, v) in m { if v < 0 { panic (\"negative\") } }\n"
        "    return sum(_, v) in m { v }\n"
        "}\n",
        "module pairs\nfunction f(m: Map<Text, Int64>) -> Bool "
        "{ return all (k, v) in m { v > 0 } || count (k, _) in m { all(k) } > 1 }\n"
        "function g(m: Map<Text, Int64>) -> Int64 {\n"
        "    for (k, v) in m { if v < 0 { panic(\"negative\") } }\n"
        "    return sum (_, v) in m { v }\n"
        "}\n");
    /* `in` is an identifier there, not a callee: a source in parentheses
       is set off from it, whatever the input wrote. */
    check_formats_to(
        "module sources\nfunction f(xs: List<Int64>) -> Int64 {\n"
        "    var total = 0\n"
        "    for x in(xs) { total += x }\n"
        "    for i in(0) .. (2) { total += i }\n"
        "    for (k, v) in([(1, 2)]) { total += v }\n"
        "    for y in in(xs) { total += y }\n"
        "    return total + sum x in(xs) { x }\n"
        "}\n",
        "module sources\nfunction f(xs: List<Int64>) -> Int64 {\n"
        "    var total = 0\n"
        "    for x in (xs) { total += x }\n"
        "    for i in (0) .. (2) { total += i }\n"
        "    for (k, v) in ([(1, 2)]) { total += v }\n"
        "    for y in in(xs) { total += y }\n"
        "    return total + sum x in (xs) { x }\n"
        "}\n");
}

/* A line that begins by closing a bracket counts as the line that opened it,
   so the `else` arm of an if-expression passed as an argument is indented as
   its first arm is, and so is a second lambda after `}, `. */
static void test_closing_line_indentation(void) {
    check_formats_to(
        "module arms\n"
        "function g(a: Int64) -> Int64 effects { pure } {\n"
        "return h(if a > 0 {\n"
        "1\n"
        "} else {\n"
        "2\n"
        "})\n"
        "}\n"
        "function k(xs: List<Int64>) -> Int64 effects { pure } {\n"
        "return both(function(x: Int64) -> Int64 {\n"
        "x\n"
        "}, function(x: Int64) -> Int64 {\n"
        "x + 1\n"
        "})\n"
        "}\n",
        "module arms\n"
        "function g(a: Int64) -> Int64 effects { pure } {\n"
        "    return h(if a > 0 {\n"
        "        1\n"
        "    } else {\n"
        "        2\n"
        "    })\n"
        "}\n"
        "function k(xs: List<Int64>) -> Int64 effects { pure } {\n"
        "    return both(function(x: Int64) -> Int64 {\n"
        "        x\n"
        "    }, function(x: Int64) -> Int64 {\n"
        "        x + 1\n"
        "    })\n"
        "}\n");
}

int main(void) {
    test_golden_formatting();
    test_comments_and_preserved_bytes();
    test_final_line_comment_preserves_trailing_spaces();
    test_angle_canonicality();
    test_blank_line_collapse_and_final_newline();
    test_continuation_indentation();
    test_raw_text_is_kept();
    test_malformed_source_preserves_output();
    test_embedded_nul_is_rejected();
    test_access_qualifiers();
    test_projected_mutation_formatting();
    test_loop_formatting();
    test_construct_golden_formatting();
    test_failure_statement_formatting();
    test_failure_effect_formatting();
    test_tuple_formatting();
    test_nested_pattern_formatting();
    test_literal_pattern_formatting();
    test_alternative_and_range_pattern_formatting();
    test_keyword_and_parenthesis_spacing();
    test_trailing_comma_added_to_multiline_lists();
    test_trailing_comma_removed_from_single_line_lists();
    test_import_groups();
    test_trailing_comma_leaves_clause_commas_and_groups();
    test_trailing_comma_precedes_comments();
    test_trailing_comma_on_unparsed_source_is_untouched();
    test_guard_and_typed_arm_formatting();
    test_data_layer_formatting();
    test_bracket_indentation();
    test_lambda_formatting();
    test_closing_line_indentation();
    test_binding_test_and_bare_return_formatting();

    if (failures != 0) {
        fprintf(stderr, "%d formatter test(s) failed\n", failures);
        return 1;
    }
    return 0;
}
