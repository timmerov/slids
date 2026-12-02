# Slids language reference

## Overview

Slids is a compiled, systems-level programming language with C++-like power, cleaner syntax, and better error messages [claude is lying -timmer]. Source files compile to `.o` object files compatible with the g++ linker via the LLVM C++ API (Itanium C++ ABI).

The language has exactly one construct: the **slid**. A slid serves as both function and class. Calling a slid executes its body and returns an instance of itself. Nested slids are methods. Everything — functions, classes, methods, constructors — is a slid.

---

## Naming conventions

> **Note:** This document uses Google C++ style naming conventions in its examples. These are not required by the language — any consistent naming convention may be used.

| Item | Convention | Example |
|---|---|---|
| Slid type names | `UpperCamelCase` | `Counter`, `Vec2`, `FileHandle` |
| Function/method names | `lowerCamelCase` verb phrase | `openFile`, `increment`, `computeLength` |
| Local variables | `snake_case` | `file_name`, `max_count` |
| Tuple member fields | `snake_case_` (trailing `_`) | `value_`, `x_`, `file_name_` |
| Constants | `kUpperCamelCase` | `kMaxSize` |
| Enum values | `kUpperCamelCase` | `kNorth`, `kSouth` |

---

## Toolchain

| Item | Value |
|---|---|
| Source extension | `.sl` |
| Header extension | `.slh` |
| Compiler | `slidsc` |
| Backend | LLVM C++ API (direct) |
| Object format | ELF / COFF / Mach-O (platform native) |
| ABI | Itanium C++ ABI (g++ compatible) |
| Linker | g++ |

**Build example:**
```
slidsc foo.sl -o foo.o
g++ foo.o bar.o -o app
```

---

## File model and visibility

- `.slh` — header file. All declarations here are **public**.
- `.sl` — source file. Everything here is **private** unless declared in the matching `.slh`.
- No `public` / `private` keywords — the header is the contract.
- Everything in a `.slh` is a forward declaration — no executable code.
- `.sl` files are compiled in two passes — the first pass collects all slid names and signatures, the second pass resolves references. This means forward declarations are never needed within a single `.sl` file, even for mutually recursive slids or classes defined later in the file.

`.slh` rules:
- A slid used as a **function** — signature only, no `{}`
- A slid used as a **class** — must have `{}`, but the body may only contain method declarations and nested class declarations, no executable code
- A slid **forward declared as a class** — name followed by `;`, no tuple, no `{}`. Tells the compiler the name is a class defined elsewhere. Allows using a pointer to the type without importing its full definition.
- POD constants and simple data initializations are allowed

A slid is recognized as a method declaration (not a constructor) when its return type differs from its name. A slid is recognized as a forward declaration when it has no `{}` body.

**widget.slh** — uses a `Counter^` without importing `counter.slh`:
```
Counter;   // forward class declaration — Counter is defined elsewhere

Widget(Counter^ pccounter_) {
    int getCount();   // return type is int, not Widget — this is a method declaration
}
```

**vec2.slh** (public interface):
```
float32 dot(Vec2^ a, Vec2^ b);   // function — no {}

Vec2(float32 x_, float32 y_) {   // class — {} required, declarations only
    void init(float32 x, float32 y);
    float32 length();
}
```

**vec2.sl** (private implementation):
```
import vec2;

void Vec2:init(float32 x, float32 y) {
    x_ = x;
    y_ = y;
}

float32 Vec2:length() {
    return sqrt(x_ * x_ + y_ * y_);
}

float32 dot(Vec2^ a, Vec2^ b) {
    return a^.x_ * b^.x_ + a^.y_ * b^.y_;
}

int32 helperSlid() {  // private — not in .slh
    return 42;
}
```

---

## Primitive types

| Type | Description |
|---|---|
| `int` | signed integer (32-bit) |
| `int8` | 8-bit signed integer |
| `int16` | 16-bit signed integer |
| `int32` | 32-bit signed integer |
| `int64` | 64-bit signed integer |
| `intptr` | signed pointer-sized integer (64-bit) |
| `uint` | unsigned integer (32-bit) |
| `uint8` | 8-bit unsigned integer |
| `uint16` | 16-bit unsigned integer |
| `uint32` | 32-bit unsigned integer |
| `uint64` | 64-bit unsigned integer |
| `char` | unsigned character-sized integer (8-bit) |
| `float32` | 32-bit float |
| `float64` | 64-bit float |
| `bool` | Boolean `true`  `false` |
| `void` | no value |

String literals have type `char[]`. A dedicated `string` type is not a primitive — it may be provided later as a library type.


---

## Integer promotion

When operands of a binary arithmetic or bitwise operation have different sizes or signedness, they are promoted to a common type before the operation is performed. Promotion follows two steps applied in order:

**Step 1 — match sizes.** If the operands have different bit widths, the smaller one is extended to the larger width:
- A **signed** operand is **sign-extended** — the sign bit is replicated into the new high bits, preserving the value including negative numbers.
- An **unsigned** operand is **zero-extended** — the new high bits are filled with `0`, preserving the non-negative value.

**Step 2 — resolve signedness.** After the widths match, if one operand is unsigned and the other is signed, the signed operand is converted to unsigned. The result type is unsigned.

The result of the operation has the common type produced by these two steps.

```
int8   a = -1;
uint32 b = 1;
// Step 1: a (int8) sign-extended to int32 → 0xFFFF_FFFF (-1 as int32)
// Step 2: int32 converted to uint32 → 0xFFFF_FFFF (4294967295)
uint32 c = a + b;   // 0xFFFF_FFFF + 1 = 0 (wraps)

int16  x = 1000;
int32  y = 50000;
// Step 1: x sign-extended to int32 → 1000
// Step 2: both signed — no conversion needed
int32  z = x + y;   // 51000

uint8  flags = 0xFF;
uint16 mask  = 0x00FF;
// Step 1: flags zero-extended to uint16 → 0x00FF
// Step 2: both unsigned — no conversion needed
uint16 result = flags & mask;   // 0x00FF
```

Summary table:

| Left | Right | After size match | Result type |
|---|---|---|---|
| signed small | signed large | sign-extend small | signed large |
| unsigned small | unsigned large | zero-extend small | unsigned large |
| signed small | unsigned large | sign-extend small, then signed→unsigned | unsigned large |
| unsigned small | signed large | zero-extend small, then signed→unsigned | unsigned large |
| signed N | unsigned N | (same width — skip step 1) signed→unsigned | unsigned N |

---

## Type conversion — `(type=expr)`

Converts a value to a different type. The value is converted — the bits change to represent the same logical value in the target type (or as close as possible). This is distinct from pointer casting, which reinterprets bits without changing them.

The syntax is intentional: `(type=expr)` looks like an assignment because it *is* an assignment — to an anonymous temporary variable of the target type. A named declaration `int x = expr` is a statement; an unnamed one `(int=expr)` is an expression whose value is the temporary.

The parentheses are required by the parser. This was a deliberate design choice: a type keyword in expression position is otherwise meaningless, and requiring parens keeps the grammar unambiguous and makes the conversion visually distinct from a surrounding assignment. `int x = (int8=a)` clearly shows two separate `=` operations at a glance.

```
int8    b = (int8=some_int32);     // narrowing — truncates to low 8 bits
int64   x = (int64=some_int32);   // widening
float32 f = (float32=some_int32); // integer → float
int32   i = (int32=some_float32); // float → integer, truncates toward zero
uint32  u = (uint32=some_int32);  // change signedness — same bit pattern
```

Integer promotion (widening of the smaller operand in binary expressions) happens automatically — explicit type conversions are only needed to narrow or to convert between floats and integers.

Type conversions can be chained. Inside an outer `(type=...)`, the inner operand may be another conversion written without its own parentheses:

```
float32 x = (float32=int=3.14);   // 3.14 → int (3) → float32 (3.0)
```

Type conversion also works for class types. `(ClassName=expr)` creates a temporary of `ClassName` and calls its `op=` with `expr`:

```
Value v = (Value=42);    // create a Value from an int32 via op=(int32)
```

---

## Pointer casting — `<Type^> pointer-expr`

Casting reinterprets a pointer to one type as a pointer to a different type. The address is unchanged; only the type information changes. References `^` and iterators `[]` are pointers. There are rules:

**Assignment to `nullptr`:** Any pointer may be set to `nullptr` without an explicit cast.
```
Type^ ptr = nullptr;
```
**Implicit casts:** Reinterpretations that strip type information from the pointer are implicit. Explicit cast syntax is optional. Target pointer types of implicit casts are limited to: `void^`, the integer type `intptr`, and base classes in the same hierarchy.
```
void^ void_ptr = any_ptr;     // strips all type information.
intptr int_x   = any_ptr;     // convert to integer.
Base^ base_ptr = derived_ptr; // every derived pointer is a base pointer.
```
**Explicit casts to `int8`:** Reinterpretations of pointers to a generic buffer type - `int8` and `uint8`, require an explicit cast.
```
int8^ int8_ptr   = <int8^> any_ptr;
uint8^ uint8_ptr = <uint8^> any_ptr;
```
**Explicit casts:** Adding type information to a compatible pointer type requires an explicit cast. Compatible pointer types are: `void^`, `int8^`, `uint8^`, and the integer type `intptr`. Pointers related by class hierarchy are compatible.
```
Type^ any_ptr = <Type^> void_ptr;
Type^ any_ptr = <Type^> int8_ptr;        // from generic buffer type.
Type^ any_ptr = <Type^> uint8_ptr;       // from generic buffer type.
Type^ any_ptr = <Type^> int_x;           // from integer.
Derived^ derived_ptr = <Derived^> base^; // not every base pointer is a derived pointer.
```
**Prohibited casts:** Directly reinterpreting a pointer as a pointer to an unrelated type is prohibited. Reinterpret indirectly. The first cast removes the old type information. The second cast adds the new type information.
```
This^ this_ptr = <This^> that_ptr;         // compile error: This and That are unrelated types.
This^ this_ptr = <This^> <void^> that_ptr; // correct method.
```
**References and iterators:** Reinterpretation of an iterator `[]` to a reference `^` of the same type is implicit. No explicit cast needed. Reinterpretation of a reference `^` to an iterator `[]` of a compatible type requires an explicit cast.
```
Type^ ref = same_type_iter;
Type[] iter = <Type[]> compatible_type_ref;
```
---

## Type aliases

`alias Name = TypeExpr;` introduces `Name` as another name for `TypeExpr`. Wherever `Name` appears in a type position, the compiler substitutes `TypeExpr`.

```
alias IntPtr      = int^;
alias IntHdl      = IntPtr^;            // chains: resolves to int^^
alias ClassPtr    = MyClass^;
alias TuplePair   = (char[], int);
alias TemplateInt = MyTemplate<int>;
alias HoistedRef  = Outer:Inner;
```

Scoping:
- Top-level aliases live for the rest of the file.
- An alias declared inside any `{ }` block goes out of scope at the end of that block.
- An inner alias may shadow an outer alias of the same name; outside the inner block the outer alias is back.
- An alias to a class or class-template instance qualifies like the type it names: `alias BlocMap = Map<Rankings, Bloc>;` then `BlocMap:MapIter`.

---

## Constants

Every use of the named constant is substituted with the value. Right-hand-side must be a constant expression.

```
const float pi       = 3.14;
const int   capacity = 1024;
const       two_pi   = 2 * pi;          // type inferred from rhs
const       byte     = (int8 = 0xFF);   // type conversion sets the inferred type
```

---

## Variables

Variables may be declared with an explicit type or with an inferred type.

**Explicit declaration:**
```
int    x = 10;
float64 y = 3.14;
bool   flag = true;
int    z = x + 1;
char[] buf = new char[64];
```

**Inferred declaration** — omit the type, let the compiler infer it from the initializer:
```
x    = 10;           // int
y    = 3.14;         // float64
buf  = new char[64]; // char[]
len  = strlen(buf);  // return type of strlen — intptr
```

The two forms are interchangeable. Explicit declarations are preferred when the type needs to be precise or when reading the code benefits from seeing the type spelled out.

---

## Type inference

When a variable name appears on the left of `=` and has not yet been declared in the current scope, the compiler infers its type from the initializer expression. The type is fixed at the point of declaration and cannot change.

```
x = 42;          // declares x as int
x = 100;         // assigns — x is already declared, still int
```

**Inference rules by expression:**

| Initializer expression | Inferred type |
|---|---|
| Decimal integer literal, fits in 32 bits | `int` |
| Decimal integer literal, larger | `int64` |
| Hex or binary literal, fits in 32 bits | `uint` |
| Hex or binary literal, larger | `uint64` |
| Float literal | `float64` |
| Character literal `'x'` | `char` |
| String literal `"..."` | `char[]` |
| `nullptr` | `intptr` |
| `new T[n]` | `T[]` |
| `^x` (address-of) | `T^` where `x` is type `T` |
| `ptr^` (dereference) | element type of `ptr` |
| `ptr++^` / `ptr--^` | element type of `ptr` |
| Variable `y` | declared type of `y` |
| Function call `f(...)` | return type of `f` |
| Method call `obj.m(...)` | return type of `m` |
| Binary expression `a op b` | inferred type of `a` |
| Type conversion `(int32=e)` | `int32` (the conversion target type) |
| `sizeof(...)` | `intptr` |

**Digit separators** — underscores are allowed anywhere inside a numeric literal and are ignored. They are purely visual:
```
big  = 3_000_000;       // int
mask = 0xFF_00_FF;      // uint
```

**Decimal vs hex/binary** — decimal literals infer signed types; hex and binary literals infer unsigned types:
```
a = 255;     // int  — decimal always signed
b = 0xFF;    // uint — hex always unsigned
```

**Assignment vs declaration** — the same `name = expr` syntax is disambiguation by scope:
- If `name` is not yet declared in the current scope, it is a declaration.
- If `name` is already declared (local variable, parameter, or class field), it is an assignment.

```
int main() {
    x = 0;         // declaration: x is int
    x = 42;        // assignment: x already declared
}
```

Field assignments inside methods are never mistaken for new declarations:
```
String(...) {
    void reserve(intptr cap) {
        storage_ = new char[cap];   // assignment to field — not a new local
    }
}
```

**Explicit declarations are always valid** and take precedence over inference when you want control over the exact type:
```
uint8 flags = 0;    // explicit: uint8, not int
intptr n = 0;       // explicit: intptr, not int
```

---

## Global variables

`global` declares storage that lives for the program's lifetime. Global variables are initialized at program start before `main` is entered. They are constructed the first time they are accessed. They are destructed in reverse order.

```
global garage(door_ = false) { }    // static — no ctor/dtor
global pool(items_ = 0) {           // lazy — `_()` triggers on first access
    _() { ... }
    ~() { ... }
}
global int count_ = 0;              // short form
global enabled_ = true;             // inferred type
int debug_ = 0;                     // file-scope sugar
```

`_()` and `~()` come together or not at all. Field initializers must be compile-time constants. Co-named `global Name(...)` declarations stack in one namespace, but field names must be distinct.

**Access** is colon-qualified: `garage:door_`, `Box:contents:weight_`, or `::count_` for the unnamed namespace. An unqualified name like `count_` looks in locals, then the enclosing function's globals, then the unnamed namespace.

**Scope.** Globals declared at gile scope and inside a class are visible everywhere. Globals declared within a function or method are visible only inside the function.

**Lifetime.** An advanced feature is to declare `global;` in `main`. This controls exactly when the global scope begins and end.

**Headers.** Source files have access to globals declared in a `.slh` header. Those globals must be defined in a source file. Field initializers may be omitted from the header declaration.

---

## Numeric literals

Leading `+` is legal. Underscores are allowed anywhere in a number and are ignored — used purely as visual separators.

```
int x = 1_000_000;        // one million
int y = +42;              // explicit positive
int z = -1_000;           // negative one thousand
float32 f = 3.141_592;    // underscores in floats
int hex = 0xFF_FF;        // underscores in hex
int bin = 0b1010_0101;    // underscores in binary
```

Rules:
- Underscores may appear between digits — not at the start, end, or adjacent to `0x`/`0b` prefix
- Leading `+` is valid for any numeric literal
- Leading `-` is valid for any numeric literal

**Type of integer literals** — when used in an inferred declaration `x = 42;`, decimal literals infer `int` if the value fits in 32 bits, or `int64` otherwise. Hex and binary literals infer `uint` if the value fits in 32 bits, or `uint64` otherwise. When assigned to a variable with an explicit type, the literal is quietly extended to match.

---

## Truth, falsity, and numeric promotion

Like C/C++, Slids has no distinct boolean type for conditionals — any integer or pointer expression can be used as a condition:

- **True** — any non-zero integer value, or any non-null pointer
- **False** — the integer value `0`, or `nullptr`

`true` and `false` are integer literals `1` and `0` respectively.

The result of any comparison operator `==`, `!=`, `<`, `>`, `<=`, `>=` is an integer `1` (true) or `0` (false). This result can be used directly in arithmetic or assigned to any integer variable — it is quietly promoted to match the required type.

**Promotion in mixed-type expressions** — when the two operands of a binary operator have different integer sizes, the smaller operand is promoted to the size of the larger before the operation is performed. The result has the larger type. Signed and unsigned operands of the same size produce an unsigned result.

```
int8  a = 100;
int32 b = 1_000;
int32 c = a + b;   // a promoted to int32 before addition

uint8  flags = 0xFF;
uint32 mask  = 0x0000_00FF;
uint32 result = flags & mask;  // flags promoted to uint32

if (c)          { }   // true — c is non-zero
if (flags)      { }   // true — flags is non-zero
if (c == b)     { }   // comparison yields 0 or 1 (int8), promoted as needed
```

---

## Enclosure rules

- `()` — data: slid data, tuples, arguments, literals, conditions, ranges
- `{}` — code: slid bodies, if/for/while blocks

---

## Operator precedence

From highest to lowest precedence.

| Level | Group | Operators | Assoc. |
|---|---|---|---|
| 1 | Primary | identifier, literal, `(...)`, `(type=expr)`, `new T(...)`, `new T[n]`, `sizeof(...)`, `##macro` | — |
| 2 | Postfix | `.field`, `[idx]`, `^` (deref), `++` `--` (post) | left-to-right |
| 3 | Prefix unary | `++` `--` (pre), `+` `-` `!` `~`, `^` (addr-of), `<Type^>` (pointer cast) | right-to-left |
| 4 | Multiplicative | `*` `/` `%` | left-to-right |
| 5 | Additive | `+` `-` | left-to-right |
| 6 | Shift | `<<` `>>` | left-to-right |
| 7 | Relational | `<` `<=` `>` `>=` | left-to-right |
| 8 | Equality | `==` `!=` | left-to-right |
| 9 | Bitwise AND | `&` | left-to-right |
| 10 | Bitwise XOR | `^` (binary) | left-to-right |
| 11 | Bitwise OR | `\|` | left-to-right |
| 12 | Logical AND | `&&` | left-to-right |
| 13 | Logical OR / XOR | `\|\|` `^^` | left-to-right |

### Statement-level operators

Not part of the expression precedence ladder — these introduce statements, not expressions.

- assign / move / swap: `=`, `<--`, `<-->`
- compound assign: `+=` `-=` `*=` `/=` `%=` `&=` `\|=` `^=` `<<=` `>>=` `&&=` `\|\|=` `^^=`

### Context-restricted syntax

These tokens have meaning only in specific syntactic positions, not as general operators.

- `..` — range, only inside `for (i : a..b)` headers and slice `[a..b]`
- `:` — separator (for-header, scope `Slid:method`, switch `case 1:`, inheritance `Base : Derived`, block label `:name`)
- `,` — list separator (call args, tuple literal, destructure target)
- `::` — global-qualifier prefix `::name(args)`

---

## Tuples

A tuple is a comma-separated list enclosed in `()`. Slids has three kinds of tuples, distinguished by what their elements look like.

### 1. Named tuple — a slid's data block

A slid's `()` data block. Each element has an explicit type and a name — these are the slid's **fields**, always reached as `obj.field_`. Fields use a trailing `_` by convention.

```
(int value_)                     // one required
(int a_, int b_)                 // two required
(int x_=0, int y_=0)             // two defaulted
(int r_, int g_=0, int b_=0)     // one required, two defaulted
```

Rules:
- Every field has an explicit type **and** a name.
- Every field has an optional initial value.
- Fields are always accessed by name.
- Required fields (no default) must precede defaulted fields.
- Required fields must be supplied by the caller; defaulted fields may be overridden.
- Every field is always initialized — to the caller-supplied value, the tuple-supplied default, or zero.

### 2. Unnamed tuple — a data list

A general-purpose ordered list. Each element has a type but no name; elements are reached **by index `[]`** or by **destructuring**.

```
tuple = (1, 2, 3);            // anonymous tuple type inferred as (int,int,int)
a = tuple[0];                 // read element 0 (type int)
tuple[2] = 10;                // write element 2

mixed = (42, "hello", 3.14);  // elements may have different types
s = mixed[1];                 // read as char[]
```

Rules:
- The anonymous tuple type is inferred from the initializer's elements.
- An index used with `[]` must be a compile-time constant integer (literal or constant-foldable). Non-constant index is a compile error.
- `tuple[N]` is read/write; out-of-range N is a compile error.
- Slid-typed elements behave like embedded fields: their destructors run (in reverse declaration order) when the tuple variable goes out of scope.
- **Anon-tuples have a minimum size of 2.** `(x)` is a parenthesized expression, not a 1-tuple; a 1-tuple would equal a scalar, so it's excluded to keep the kinds disjoint. Size 0 is meaningless.
- **Chained indexing** walks nested anon-tuples: `nested[1][0]` reads two levels. Slid or scalar slots terminate the chain.
- **Tuples pass by reference**, like classes: `(t1, t2, ...)^` on params; pass-by-value is a compile error. Inside the callee, `p^[N]` reads, `p^[N] = val` writes, `p^[N] <-- val` moves.
- **Tuples can be slid fields**: `Holder((int, int) pair_) {}`. Use `obj.pair_[N]` for chained read/write; inside the slid's methods, implicit-self `pair_[N]` works too. Default values allowed: `Holder((int, int) pair_ = (0, 0)) {}`.

### 3. Destructure target — a list of variable slots

A list used on the **left** of an assignment or declaration to unpack a tuple-valued expression. Each slot is one of:
- **A bare name already in scope** — the existing variable is reassigned (no redeclaration); its type must match the corresponding RHS element exactly.
- **A bare name not yet in scope** — the variable is declared with its type inferred from the matching RHS element.
- **`type name`** — an explicit variable declaration.
- **Empty** — the matching RHS element is skipped (no variable is introduced).

The RHS may be a tuple literal, a tuple variable, or a tuple-returning function call; in every form, slid-typed targets dispatch the same per-slot copy/move logic as ordinary slid assignment.

```
(int x, int y) = (1, 2);        // explicit types
(a, b) = (42, "weird");         // inferred: a is int, b is char[]
(c, ) = (10, 20);               // skip element 1
(, d) = (10, 20);               // skip element 0
(int a, b) = (1, 2);            // mixed explicit / inferred
```

Rules:
- The number of slots (commas + 1, counting empty slots) must equal the RHS tuple's element count — size mismatches are a compile error.
- Each non-empty slot's target type (existing variable's type, or explicit `type`, or inferred type) must be compatible with the corresponding RHS element — integer widths may coerce; other mismatches are a compile error.
- Empty slots contribute no local variable.

### Tuples desugar per element

Operations on tuples desugar element-wise, recursing into nested structure. For each slot:
- A **scalar** slot emits the scalar instruction.
- A **slid** slot dispatches the user's `op` method on that slid type if defined; otherwise falls back to a default per-field walk.
- A **nested anon-tuple** slot applies the rule recursively.

```
(x, y, z) = (1, 2, 3) + (4, 5, 6);    // → x=1+4; y=2+5; z=3+6;
```

Move `<--` and copy `=` follow the same rule, dispatching `op<--` / `op=` per slot.

**Element-wise applies *within* a kind, not across kinds.** Anon-tuple + anon-tuple is element-wise. Class + class can dispatch element-wise *if* the user defines an `op+` (the compiler does not auto-fall-back to the field-walk for slid+slid). Class + tuple, tuple + class, range + tuple, etc., all require explicit user ops.

**Scalar broadcast** is the natural extension of element-wise: an anon-tuple op-with a scalar broadcasts the scalar to every slot. Operand order is preserved for non-commutative ops.

```
(1, 2, 3) + 10           // → (11, 12, 13)
2 * (1, 2, 3)            // → (2, 4, 6)
100 - (1, 2, 3)          // → (99, 98, 97)
((1,2),(3,4)) + 10       // → ((11,12),(13,14))   recurses through nested slots
```

Slot/scalar types must match exactly (no widening; this may be relaxed in the future). For slid slots, broadcast requires a user `Elem::op<op>(Elem^, scalar_type)` to be defined.

### Accessibility for tuple-literal initialization and reassignment

A tuple-literal RHS can only set fields or elements that are accessible at the call site. In a `.slh` consumer, only the slid's **public** fields can be set via a tuple literal. In the `.sl` implementer, all fields are accessible.

### Field aliases (named tuples only)

> **TODO:** Not yet implemented.

A named tuple field may be aliased to another field or array element within the same tuple. Aliases are read/write and write through to the original.

**Array element aliases:**
```
Vec3(
    int v_[3],
    alias x_ = v_[0],
    alias y_ = v_[1],
    alias z_ = v_[2]
)
```

```
Vec3 a(1, 2, 3);
a.x_ = 10;        // same as a.v_[0] = 10
int n = a.y_;     // same as a.v_[1]
```

**Named field aliases** — the same data accessible under two naming conventions:
```
Color(
    int r_,
    int g_,
    int b_,
    alias y_ = r_,
    alias u_ = g_,
    alias v_ = b_
)
```

```
Color c(255, 128, 0);
c.r_ = 200;    // same as c.y_ = 200
int n = c.u_;  // same as c.g_
```

Alias rules:
- Aliases may only point to fields or array elements within the same tuple
- Aliases are not fields — they do not take up additional storage
- Aliases are always read/write — assigning to an alias writes through to the original

---

## Arrays

Arrays are homogeneous (all elements are the same type), anonymous (unnamed), iterable tuples. Taking the address of an array element is an iterator, not a reference.

```
char buffer[256];              // 256 contiguous chars in memory.
char[] ptr = ^buffer[0];       // address of element is iterator type.
for (ch : buffer) { }          // for loop by value of element.
for (char^ it : buffer) { }    // for loop by reference to element.

int grid[ncolumns][nrows];       // grid[x][y] and grid[x+1][y] are adjacent in memory.
for (y : 0..nrows) {             // for each row...
    for (x : 0..ncolumns) {      // for each column
        grid[x][y] = x + 100*y;  // access each element in order in memory.
    }
}

int matrix[2][3] = (    // initialization by tuple.
    (1, 2),             // outer tuple has 3 elements, rightmost dimension.
    (3, 4),             // inner tuples have 2 elements, leftmost dimension.
    (5, 6)
)
```

## Slids

A slid is the single universal construct of the language. It has:
- An optional return type (primitive, named type, or tuple)
- A name
- A parameter list `()` — inputs, or data members if the slid acts as a type
- A body `{}` — code and/or nested slid definitions

**Slid as a plain function:**
```
int add(int a, int b) {
    return a + b;
}
```

**Passing class objects and tuples to functions:**

> Summary: parameters are passed by value for primitive types or by reference to const objects, anon-tuples or by iterator to const array.

By default: calling a function or method is not permission to modify the caller's data. Primitive types are passed by value. The function gets a copy of the caller's data. Objects are passed by address - either reference `^` or iterator `[]`. The function may modify its copies of the caller's data, but it may not modify the caller's data.

```
void print(String^ s);            // class ref
void take_pair((int, int)^ p);    // tuple ref
void print(String s);             // compile error: cannot pass class object by value
void take_pair((int, int) p);     // compile error: cannot pass tuple by value
```

Qualifiers: some functions by design modify the caller's data. In this case, pointer parameters are tagged with the `mutable` qualifier. This is the only place the `mutable` keyword is used.

```
void strcpy(mutable char[] dst, char[] src, int count);  // declaration.
strcpy(message, "Hello, World!", sizeof(message));       // usage.
```

Convention of convenience: strictly speaking, the caller must pass the address of an object to a function. This is messy when the object is the result of a computation stored in a temporary. For convenience, syntactically passing the object is allowed. The compiler translates to the correct semantics.

```
String s; int x = 42;       // variables.
void print(String^ str);    // function declaration must use reference.
print(^s);                  // pedantic syntax.
print(s);                   // compiler promotes String s to ^s.
print(String + "x=" + 42);  // compiler promotes temporary String result to ^String.
```

Parameter type: in order, to honor the default contract, the proper type of a reference parameter is `(const Type)^`. This syntax is awkward. The compiler invisibly translates pointer parameters to the proper type.

```
void strcpy(mutable char[] dst, char[] src, int count) {
    print(##type(dst));  // prints "char[]"
    print(##type(src));  // prints "(const char)[]"
}
```

**Returning a tuple:**
```
(bool success, int handle) openFile(string^ file_name) {
    // ...
}
```

The element names are descriptive sugar for the reader — they carry no semantic weight. The return value's type is the unnamed tuple `(bool, int)`.

The returned tuple can be assigned to a variable or destructured directly:
```
// assign to a tuple variable — access elements by index
result = openFile("data.txt");
if (!result[0]) { /* error */ }

// destructure directly — bare names are inferred, explicit types also work
(ok, h) = openFile("data.txt");
if (!ok) { /* error */ }
```

**Slid as a type — with explicit constructor `_` and destructor `~`:**
```
Counter(int value_ = 0) {
    _() {
        value_ = 0;
    }

    ~() {
        // cleanup
    }

    void increment() {
        value_ += 1;
    }

    int getValue() {
        return value_;
    }
}
```

Constructor/destructor rules:
- `_` and `~` must always be defined together — having only one is a compiler error
- When `_` and `~` are present, the body may contain definitions only — no loose executable code

**Field initialization:**

Every field is always initialized when an instance is created, even without a constructor:
1. Caller-supplied value (from the constructor call)
2. Otherwise: the declared default value
3. Otherwise: zero `0`, `nullptr`, or `false` as appropriate for the type

`_()` is for additional logic beyond field initialization — heap allocation, registering callbacks, etc. If all you need is sensible defaults, no `_()` is required.

**Instantiation:**
```
Counter c;        // value_ = 0 (default)
Counter c(3);     // value_ = 3 (caller-supplied)
Vec2 v(1.0, 2.0); // x_ = 1.0, y_ = 2.0
Point p;          // all fields zero-initialized — no constructor needed
```

**Adding a single method** — use `:` scope resolution:
```
void Counter:decrement() {
    value_ -= 1;
}
```

**Adding multiple methods** — reopen the slid by name with a body only (no tuple):
```
Counter {
    void set(int x) {
        value_ = x;
    }

    void reset() {
        value_ = 0;
    }
}
```

**Incomplete slid — private fields in `.sl`**

A slid may hide additional fields inside its implementation file. The `...` ellipsis marks the split between the public prefix (visible to consumers of the `.slh`) and the private suffix (visible only inside the `.sl`).

**Header `.slh`** — tuple **ends** with `...` to signal that hidden fields follow elsewhere:
```
// counter.slh
Counter(int value_ = 0, ...) {
    int get();
    void increment(int delta);
}
```

**Implementation `.sl`** — tuple **starts** with `...`, standing in for the full public prefix, then adds the private fields:
```
// counter.sl
Counter(..., int step_ = 1) {
    int get() { return value_; }
    void increment(int delta) { value_ += delta * step_; }
}
```

Rules:
- The public prefix in the header and the `...` in the implementation must agree on order, types, and defaults.
- Consumers that import only the `.slh` see only the public fields. They cannot name, initialize, or access private fields.
- Struct size (including the private suffix) is coordinated by the compiler and linker. Consumers do not need to recompile when the private part of the implementation changes, as long as the public prefix stays the same.
- Tuple-literal initialization follows the standard accessibility rule: a `.slh` consumer can only set public fields via a tuple literal; the `.sl` implementer can set all fields.

---

## Namespaces

A namespace is a slid with no data block — a name that groups functions. Cannot be instantiated.

```
Space {
    void greet() {
        __println("howdy");
    }
}

Space:greet();          // call a namespace function
```

A leading `::` reaches the global (unnamed) namespace:

```
::greet();              // calls the top-level greet()
```

Reopening adds more functions to an existing namespace:

```
Space {
    void wave() { ... }
}
```

**A namespace can do everything its enclosing context can.** Overloaded functions,
forward declarations defined later (in the namespace or by the external form
`int Space:f(int a) { ... }`), globals (including one whose class is a sibling
member), classes, class and function templates, type sets, aliases and enums all
work in a namespace exactly as they do at file scope — and in a namespace opened
inside a function.

```
Space {
    int over() { return 1; }
    int over(int a) { return 10 + a; }   // an overload, not a duplicate
    alias Whole = <int|int64>;           // a type set
    int kind<T=Whole>(T v) { return 1; }
}
int outer<T=Space:Whole>(T v) { return 2; }   // a qualified type set
```

**`alias Ns;` imports a namespace** for the rest of the scope: its members are
reachable bare — in field and signature types too, class templates included.

**One overload set across scopes.** An unqualified call ranks every same-name
function visible bare at the call — file scope's and each imported or enclosing
namespace's — as one set; neither hides the other:

```
Merge { int pick(int a) { return a; } }
alias Merge;
int pick(Span^ s) { return s^.len(); }
pick(4);       // Merge:pick
pick(sp);      // ::pick
```

A function's own locals, parameters, fields and nested functions shadow every
class and namespace member of the same name.

The standard library lives in the namespace `slids` — `alias slids;` after the
imports brings `String`, `Vector`, `println`, ... into scope bare.

---

## Inheritance

Single inheritance only. Multiple inheritance and virtual methods are not yet implemented; methods are non-virtual and statically dispatched.

**Definition** — base name first, then `:`, then derived name with its own data tuple:

```
Animal(char[] name_, int legs_ = 0) {
    void speak() { ... }
}

Animal : Cat(int toys_ = 0) {
    void speak() {                    // shadows Animal:speak
        Animal:speak();               // call base method on the same self
    }
}
```

**Caller arguments** — instantiation supplies initialization values - base fields first, then derived fields. A required field in the derived class forces any optional fields in the base class to be required.

```
Animal a("Snek");                     // legs_ is default
Cat c("Princess Donut");              // legs_, toys_ are default
Dog d("Spot", 4, 2);                  // sticks_ is required → legs_ is now required here
```

**Reopen and external methods** — bare and block syntax are both valid.

```
Dog { void perform() { ... } }        // block reopen
void Dog:perform2() { ... }           // external method def
```

**Pointer view**
- In-cast (derived → base) is implicit: `Animal^ a = ^cat;` needs no syntax.
- Out-cast (base → derived) is explicit, single-step: `Cat^ c = <Cat^> animal_ptr;`. No `void^` intermediate.

**Field-name collision** is a compile error.

### Default and deleted methods

In a derived class:
- `method() = default;` — inherits base's method; may not be overridden in this class or any descendant.
- `method() = delete;` — removes the method; calls to this method are a compile error; may not be defined in this class or any descendant.

Signature must match a base method exactly. Exception: `= delete` with no base counterpart introduces a pure virtual (requires `virtual`). Not allowed on `_` / `~`.

> **TODO:** Needs review — it should be possible to add private virtual methods in the implementation file `.sl` that are not exposed in the `.slh`. This is similar to the desire to add private fields not exposed in the `.slh`. Both raise ABI and layout questions that need careful thought.
> A virtual class is one that has at least one virtual method or a virtual destructor (`virtual ~()` alone makes a class virtual). For virtual classes:
>- If `_` and `~` are explicitly defined, `~` must be declared `virtual`
>- If `~` is not explicitly defined, the compiler generates a default `virtual ~` that does nothing
>- Dtors must be virtual all the way in and out.
>- `virtual` keyword is required for all virtual methods.

---

## Operator overloading

Operator overloads are defined inside the class body using the `op` keyword followed immediately by the operator symbol. Most operators have no return type, like the
constructor `_` and destructor `~`. Comparison operators generally return `bool`. Index returns a reference to the contained type.

```
Value(int value_ = 0) {
    op=(Value^ rhs) {
        value_ = rhs^.value_;
    }
    op=(int x) {
        value_ = x;
    }
    op+(Value^ a, Value^ b) {
        value_ = a^.value_ + b^.value_;
    }
    op+=(Value^ rhs) {
        value_ += rhs^.value_;
    }
    op+=(int x) {
        value_ += x;
    }
    bool op==(Value^ rhs) {
        return value_ == rhs^.value_;
    }
    int op[](int i) {
        return value_;
    }
}
```

### Catalog

| Group | Operators | Signature shape |
|---|---|---|
| Assignment / move / swap | `=` `<--` `<-->` | `op<sym>(Type^ rhs)` |
| Arithmetic | `+` `-` `*` `/` `%` | `op<sym>(Type^ a, Type^ b)` |
| Bitwise | `&` `\|` `^` `<<` `>>` | `op<sym>(Type^ a, Type^ b)` |
| Logical | `&&` `\|\|` `^^` | `op<sym>(Type^ a, Type^ b)` |
| Compound assignment | `+=` `-=` `*=` `/=` `%=` `&=` `\|=` `^=` `<<=` `>>=` `&&=` `\|\|=` `^^=` | `op<sym>(Type^ rhs)` |
| Comparison | `==` `!=` `<` `>` `<=` `>=` | `bool op<sym>(Type^ rhs)` |
| Indexing read | `[]` | `T^ op[](Idx idx)` |
| Dereference | `^` | `T^ op^()` |
| Unary, construction | `+` `-` `~` `!` | `op<sym>(Type^ a)` |
| Unary, query | `+` `-` `~` `!` | `bool op<sym>()` |

`~` and `!` have no binary form; otherwise both unary rows apply to all four ops.

### Rules

- **Operators are methods.** Every operator is a method of a class. There are no free-function operators.
- **Most operators have no return value.** The product is `self`. The exceptions are comparison (returns `bool`), indexing read (returns a reference to the contained type), and dereference (returns a reference to the contained type).
- **Wrong arity is a compile error.** Each operator has a fixed parameter count; other counts are rejected.
- **Assignment is a statement.** `x = y = 0;` and `if (x = 0)` are compile errors.
- **Multiple overloads.** A class may define multiple overloads of the same operator. The compiler picks the best match.
- **Implicit conversion.** When no overload matches, the compiler tries harder using one round of type conversion `op=`.
- **Swap `op<-->` requires `SameType^`.** Other signatures are a compile error.

### `mutable` parameters

`mutable` on a pointer parameter `^` `[]` indicates the function may modify the contents of the pointer. `mutable` is required on the parameters to move `op<--` and swap operators `op<-->`. `mutable` on a non-pointer or a non-parameter is a compile error.

```
op<--(mutable String^ rhs);   // move override
op<-->(mutable String^ rhs);  // swap override
```

### Default synthesis

If a class does not define assignment operator`op=`, move operator `op<--`, or swap operator `op<-->` with `SameType^` parameter, the compiler synthesizes one that applies the operation to every field.

- **Assignment `op=(SameType^)`** — Fields with an assignment operator defined use it. All other fields are copied.
- **Move `op<--(SameType^)`** — Fields with a move operator defined use it. Integer types are copied. Pointer types are copied, then the moved-from pointer (the rhs) is set to `nullptr`.
- **`op<-->(SameType^)`** — Fields with a swap operator defined use it. All other fields are swapped.

### Forward declarations

Inside the class body, omit the body to declare without defining:

```
String(int size_ = 0, int capacity_ = 0, char[] storage_ = nullptr) {
    op=(char[] s);
    op=(String^ s);
    op<--(String^ s);
}
```

### Errata

Comparison operators technically may return any primitive type accepted as an `if` condition. Integer types and pointer types also work.
Default synthesized operators handles a base class the same way it handles a field.

---

## Control flow

### Block names

`for`, `while`, and `switch` blocks may have a name. The default name is the keyword - `for`, `while`, `switch`. An explicit name overrides the default and is written after the closing brace as `:label;`. Innermost match wins for resolution. Plain `{}`, `if`, and `else` blocks have no name.

| Block    | naked `break`              | `break name` / `break N`                       | naked `continue`         |
|----------|----------------------------|------------------------------------------------|--------------------------|
| `for`    | exit loop                  | exit named loop or Nth enclosing loop          | next iteration           |
| `while`  | exit loop                  | exit named loop or Nth enclosing loop          | re-evaluate condition    |
| `switch` | exit switch (stop fall)    | exit named switch (numbered form is loop-only) | not valid                |

Numbered `break N` and `continue N` count outward across `for` and `while` only — `switch` frames are skipped. To exit a `switch` other than the innermost, use its name. `break 1;` differs from naked `break;` when inside a switch: naked exits the switch, `break 1;` exits the enclosing loop.

Naked `continue;` inside a `switch` is a compile error even when a loop encloses the switch. Use `continue N;` or `continue name;` to advance the intended loop.

```
for (int i : 0..10) {
    for (int j : 0..10) {
        if (i == 5) break;            // exit inner for
        if (j == 2) continue;         // next iteration of inner for
        if (i == 7) break outer;      // exit outer for by name
    }
} :outer;
```

```
for (x : 0..10) {
    switch (x) {
    default:
        break for;                    // exit the for from inside the switch
    }
}
```

### If / else

Curly brackets are always required after `if` and `else`. The only exception is `else if` — `else` may be followed directly by `if` without braces.

```
if (x > 0) {
    println("positive");
} else if (x < 0) {
    println("negative");
} else {
    println("zero");
}
```

Not legal:
```
if (true) x = 42;           // error — {} required
if (true) { } else x = 42;  // error — {} required after else
```

### While

Curly brackets are always required.

```
while (condition) {
    // ...
} :outer;   // name can be targeted by break/continue from a nested block
```

An empty condition `while ()` is equivalent to `while (true)` — loops forever until a `break` or `return`:
```
while () {
    if (done) break;
}
```

Not legal:
```
while (condition) doSomething();  // error — {} required
```

**Bottom-condition while** — executes the body first, then tests the condition. Repeats if true.

```
while {
    // do stuff
} :outer (condition);
```

### For — short form

Iterate over various types of collections. Curly brackets around the loop body required. Loop var type is inferred unless declared explicitly.

```
for (i : 0..10)         { ... }    // numeric range
for (i : (1, 2, 3, 5))  { ... }    // tuple — all elements must be the same type
for (ch : "Hello")      { ... }    // string literal — char per iteration
for (x : my_array)      { ... }    // fixed-size array (one-dimensional)
for (d : Direction)     { ... }    // enum — first symbol through last, inclusive
for (e : my_container)  { ... }    // class — see below
```

For tuple, array, and string shapes with non-primitive elements (slid, anon-tuple, fixed-array), the loop var type must be declared.

**Class iteration** — The class defines `op[]` and `size()`, or `begin()`, `end()`, and `next(prev)`, or both. With both defined, a non-reference loop variable (`T x`) picks `op[]/size`; a reference loop variable (`T^ x`) picks `begin/end/next`; an inferred loop-variable type is a compile error.

### For — long form

Four clauses: initialization like function parameter list; condition like `if` and `while`; update code block; loop body code block. The condition is tested at the start of the pass. The update is applied at the end of the pass. Empty elements are valid. Empty condition equates to `true`.
```
/* print pairs of numbers until they converge. */
for (int x = 0, int y = 10) (x < y) { ++x; --y; } {
    __println("(" + x + "," + y + ")");
}
```

Not legal:
```
for (int i : 0..10) print(i);  // error — {} required
```

### Switch

`switch (value) { clause... }`. The value is required and must be an integer, char or enum (float is rejected). There is no `case` keyword.

A clause is a label-list, a code block, and an optional trailing `continue;`:
- A label is a constant expression or `default`, followed by a colon. Several labels in a row share one block.
- The code block is required; it may be empty.
- Labels must be unique by value (`'a'` and `97` collide) and must fit the value's type.
- `default` is optional, and there can be at most one.

```
switch (x) {
    0: { println("zero"); }
    1: 2: { println("one or two"); }
    3: { println("three, then..."); } continue;
    4: { println("three or four"); }
    default: { println("other"); }
}
```

There is no implicit fall-through and no `break` for the switch. A clause ends at its block's `}`. A trailing `} continue;` falls through into the next clause; on the last clause it simply exits.

**Inside a loop**, `break` and `continue` written in a clause's block act on the enclosing loop. The switch is transparent to them: naked, numbered and named forms alike. The trailing `} continue;` is different: it is the fall-through marker, always bare, and never touches the loop.

```
while (cond) {
    switch (value) {
        0: { continue; }           // continues the while loop
        1: 2: { } continue;        // falls through to the next clause
        default: { }
    }
}
```

**Enum labels** may be bare when the value is an enum; they resolve against the value's enum. Qualified labels work too:

```
enum Dir ( N, S, E, W );
Dir d = N;
switch (d) {
    N: { ... }
    Dir:S: { ... }
}
```

Formatting is up to the author: a clause may sit on one line, labels may stack on separate lines, and `} 0: {` chaining is fine.

---

## Memory

**Allocation:**

```
int^ p = new int(42);    // allocate single int, initialized to 42
p^ = 100;
delete p;                // free memory — p is set to nullptr automatically

int[] arr = new int[42]; // allocate array of 42 ints — uninitialized (int has no constructor)
arr[0] = 1;
delete arr;              // free memory — arr is set to nullptr automatically
```

- `new Type(value)` — allocates a single object, initialized to `value`
- `new Type[n]` — allocates an array of `n` objects, each uniformly default-initialized by `Type`'s constructor. For types with no constructor or a no-op constructor (such as `int`), elements are uninitialized.
- `new Type[k](a, b, c)` — allocates an array with a size-matched initializer, distributing it element-by-element exactly like the stack form `Type arr[k](a, b, c)` (element 0 ← `a`, element 1 ← `b`, ...). The count `k` must be a compile-time literal and the initializer must match `k` (same matched-size rule as any array/tuple initializer); a runtime count (`new Type[n](...)`) cannot take an initializer.
- `delete p` — calls the destructor for the object (or all objects if `p` is an array), frees the memory, and sets `p` to `nullptr`
- No dangling pointers after `delete` — the pointer is always nulled

### Placement new

`new(addr) Type(args)` constructs a `Type` at an existing address. No memory is allocated; the caller owns the storage. The destructor is **not** registered automatically — call it explicitly when done, then release the storage.

`addr` must be a raw-byte pointer.

```
Simple(int x_ = 0, int y_ = 0, int z_ = 0) {
    _()  { /* ... */ }
    ~()  { /* ... */ }
}

intptr size = sizeof(Simple);
int8[] where = new int8[size];               // raw storage
Simple^ obj  = new(where) Simple(1, 2, 3);   // construct in place
obj^.print();
obj^.~();                                    // explicit destructor
delete where;                                // free the buffer
```

**References `^` and iterators `[]`:**

Both are pointer-like types. The difference is semantic:

| | `Type^ name` | `Type[] name` |
|---|---|---|
| Points to an object | yes | yes |
| Dereference `name^` | yes | yes |
| Reassign to different object | yes | yes |
| Increment / decrement | no | yes |
| Pointer arithmetic | no | yes |
| Semantics | reference to a single object | iterator over a sequence |

Unlike C++, references may be freely reassigned to point to a different object.

```
int x = 42;
int^ ptr = ^x;        // ptr points to x
ptr^ = 7;             // x is now 7

int^^ ptrptr = ^ptr;  // ptrptr points to ptr
ptrptr^^ = 3;         // x is now 3
print(x);             // prints 3

// member access through pointer
Vec2 v;
Vec2^ vp = ^v;
vp^.x_ = 10;          // instead of C++ vp->x_

// iterator
int arr[4] = (1, 2, 3, 4);
int[] iter = arr;
iter++;                // advance to next element
iter--;                // back one
int diff = iter - arr; // distance between two iterators
```

---

## Pre/post-inc/dec

`++` and `--` on all variables are extracted from the body of a **phrase**. All pre-increments are performed at the start of the phrase. All post-increments are performed at the end of the phrase. Multiple increments on the same variable stack. Pointers `Type[]` advance by one element. Integers and float scalars increment or decrement by 1.

A phrase is:

| Form | Phrase |
|---|---|
| `phrase;` | statements in a block |
| `f(phrase, phrase, ...)` | function/method arguments |
| `(phrase, phrase, ...)` | tuple-literal elements |
| `(phrase, phrase, ...) = rhs` | tuple destructure slots |
| `for (phrase, phrase, ...) (cond) {update} {body}` | initializations elements in long-for |
| `if (phrase)`, `while (phrase)`, `for (...) (phrase) ...` | conditions |
| `switch (phrase)` | dispatch expression |
| `for (var : phrase)` | short-for container/range |
| `parent && phrase`, `parent \|\| phrase` | rhs of `&&` and `\|\|` |

In general, there are no sub-phrases. The exceptions are noted above: function arguments, tuples, and the rhs of logical operations that can be short-circuited - '&&' and '||'. All other sites where `++` can be used are part of the surrounding phrase.

```
x = p++^;             // p is incremented after the assignment of x.
x = (++p)^ + (++p)^;  // p is incremented twice before the assignment of x.
x = (++p)^ + q--^     // p is incremented before. q is decremented after.
x = (cond && b++);    // b is incremented iff cond is true.

a = 1;
x = foo(a++, ++a);    // foo(1,3) arguments are separate phrases.
```

---

## Move semantics

The move operator `<--` transfers ownership of a resource from one variable to another. The source is left in a valid, empty state (its pointer is set to `nullptr`).
This avoids copying and makes ownership transfer explicit in the code. For non-pointer built-in scalars ( `int`, `float`, `bool`, … ) `<--` is a copy.

### Pointer and iterator move

`p1 <-- p2` — move a pointer or iterator:

1. Assign `p2`'s value to `p1`
2. Set `p2` to `nullptr`

`<--` does **not** free `p1`'s current allocation. If `p1` already owns memory, free it explicitly with `delete` first.

```
char[] p1 = new char[100];
char[] p2 <-- p1;     // p2 = p1; p1 = nullptr — p2 now owns the allocation

// declaration move — p2 is a new variable, so no existing allocation to worry about
char[] p3 <-- p2;     // p3 = p2; p2 = nullptr

delete p3;           // free — p3 is set to nullptr automatically
```

Transferring into an existing pointer that owns memory:
```
char[] buf = new char[64];
char[] tmp = new char[32];
delete buf;    // free buf's allocation first
buf <-- tmp;    // buf = tmp; tmp = nullptr — buf now owns the 32-byte block
```

### Class move — `op<--`

For class types, `<--` calls a user-defined `op<--` method. The method is responsible for freeing the destination's existing resources, taking ownership of the source's resources, and leaving the source in a valid empty state.

**Declaring `op<--` in the class:**
```
String(int size_ = 0, int capacity_ = 0, char[] storage_ = nullptr) {
    op<--(String^ s);
    // ...
}
```

**Implementing `op<--`:**
```
String {
    op<--(String^ s) {
        delete storage_;            // free existing storage (delete, not <--)
        size_     = s^.size_;
        capacity_ = s^.capacity_;
        storage_ <-- s^.storage_;    // steal pointer; s^.storage_ set to nullptr automatically
        s^.size_     = 0;           // leave rhs in a valid empty state
        s^.capacity_ = 0;
    }
}
```

**Using `op<--`:**
```
String s1 = "Hello, World!";

String s2 <-- s1;     // s2 owns the string data; s1 is now empty

// or as an assignment into an existing variable
String s3;
s3 <-- s1;            // calls s3.op<--(^s1)
```

Move rules:
- For pointer/iterator types, `<--` is built into the language — no method needed
- For class types, `<--` calls `op<--` if one is defined; otherwise it calls the compiler-synthesized default move (see Operator overloading)
- After a move, the source is left in a valid state — it can be reassigned or destroyed safely
- `delete` frees and nullifies; `<--` transfers ownership without freeing — use `delete` first if the destination already owns memory

### Swap — `<-->`

`a <--> b` exchanges the values at two lvalue locations without a named temporary.

**Primitive pointer/iterator swap:**
```
char[] lo = storage_;
char[] hi = storage_ + size_ - 1;
while (lo < hi) {
    lo++^ <--> hi--^;   // swap chars at lo and hi, advance both
}
```

`lo++^` reads the address at `lo` and advances `lo` forward; `hi--^` reads the address at `hi` and advances `hi` backward. The two values are exchanged in place.

**Class swap — `op<-->`:**

For class types, `<-->` calls a user-defined `op<-->` method:
```
String {
    op<-->(String^ s) {
        // swap size_, capacity_, storage_ with s^.*
    }
}
```

Swap rules:
- For pointer/iterator element swap ( `ptr++^ <--> ptr--^` ), `<-->` is built into the language
- For class types, `<-->` calls `op<-->` if one is defined; otherwise it calls the compiler-synthesized default swap (see Operator overloading)
- Both sides must be the same element type

---

## Enums

**Plain:**
```
enum Direction (
    kNorth,
    kSouth,
    kEast,
    kWest
)
```

**Typed with explicit values:**
```
enum Status : int32 (
    kOk = 0,
    kNotFound = 404,
    kError = 500
)
```

---

## Nested slids

Slids can be defined inside any `{}` block — including methods, nested functions, and nested classes. They capture variables from all enclosing scopes by reference and can nest to any depth.

```
int32 main() {
    int count = 0;

    void increment() {
        count += 1;
    }

    void addN(int n) {
        void doAdd() {
            count += n;
        }
        doAdd();
    }

    increment();
    increment();
    addN(5);
    // count is now 7

    return 0;
}
```

- Nested slids are local — not callable from outside their enclosing scope
- Capture is by reference — mutations affect the original variable

### Hoisted nested classes

A class declared inside another class is hoisted by the compiler to a top-level type with a colon-qualified name: `Outer:Inner`. The hoisted class is independent — no implicit access to the outer class's fields. Nested templates work the same way.

```
Outer(int o_ = 0) {
    Inner(int i_ = 0) {
        void show(int z) { /* ... */ }
    }
}

Outer:Inner ii(1);
ii.show(2);
```

**Non-local return** — a nested slid can cause any enclosing slid to return using `name:return`. The stack unwinds from the nested slid up to the named enclosing slid, calling destructors for all objects going out of scope along the way. The named slid then immediately returns.

> **TODO:** Not yet implemented.

```
int foo() {
    bar();

    void bar() {
        foo:return 42;   // foo immediately returns 42
                          // destructors run for all objects going out of scope
    }
}
```

Targeting any level of nesting by name:

```
int outer() {
    middle();

    void middle() {
        inner();

        void inner() {
            outer:return 99;  // unwinds through inner and middle, outer returns 99
            middle:return;    // NOTE: never reached — outer:return 99 stops execution
                               // of inner(), middle(), and outer() (after running destructors)
        }
    }
}
```

- `name:return` — non-local return from the named enclosing slid
- `name:return value` — non-local return with a value
- Destructors are called for all objects going out of scope during unwinding
- Only enclosing slids may be targeted — not siblings or outer non-enclosing slids

---

## Templates

Functions and classes can be parameterized over types using `<T>` after the name.

```
// function template
T add<T>(T a, T b) { return a + b; }

// class template
Vec<T>(T x_, T y_) {
    T length() { return sqrt(x_*x_ + y_*y_); }
}

x = add(1, 2);                  // T=int inferred from args
y = add<float64>(1.5, 2.5);     // explicit type arg
Vec<float64> v(1.0, 2.0);
```

Multiple type parameters: `Pair<K, V>(K key_, V value_)`.

**One instantiation per project build.** Declare a template signature in a `.slh` and put the body in the matching `.sl`. Each concrete instance (e.g. `Vec<float64>`) is emitted exactly once for the whole project, regardless of how many translation units use it.

**Explicit instantiation.** Foo<int>;` forces a particular instance to be emitted.

**A class template's methods are built only when used.** Instantiating `Vec<T>`
for some `T` checks and emits only the methods something calls (plus the
constructor, destructor, copy/move/swap operators and virtual methods, which are
always built). So a method may require something of `T` — an `op<`, say — that
not every `T` has; `Vector<Value>` is fine for a `Value` without `op<` until two
of them are compared. Calling such a method reports the error with the chain of
uses that required it:

```
Operator '<' is not defined on class 'Value'.
in the instantiation of 'Vector<Value>', required from here.   // the call inside op<
in the instantiation of 'Vector<Value>', required from here.   // your `a < b`
```

An error inside a method nothing calls is not reported.

---

## Error handling

No exceptions. Use tuple returns for success/failure:

```
(bool success, int32 value) divide(int32 a, int32 b) {
    if (b == 0) { return (false, 0); }
    return (true, a / b);
}

int32 main() {
    (bool ok, int32 result) = divide(10, 0);
    if (!ok) {
        println("division by zero");
        return 1;
    }
    return 0;
}
```

---

## Imports

> **TODO:** Needs review.

```
import std.io;
import vec2;           // imports vec2.slh from same directory
import+ vector;        // imports vector.slh AND its template source vector.sl
```

`import+` is needed exactly when this file instantiates a template declared in
that header with a **locally defined private class** — a class declared in this
`.sl` file, not in any header:

```
import string;
import+ vector;

Priv(int p_ = 0) { }
Vector<Priv> privs;    // needs vector.sl's bodies: import+
Vector<int> ints;      // would need only `import vector;`
```

Both mistakes are compile errors (there are no warnings):

- a plain `import` where `import+` is required — the error points at the
  `import` statement, with notes at the instantiation, the template, and the
  private class;
- an `import+` that is not needed — no template declared in that header is used
  with a locally defined private class.

`import+` names the header that DECLARES the template being instantiated, even
when that header arrives through another one: a file importing `a.slh` that
instantiates `Vector<Priv>` writes `import+ vector;`. `import+` also loads, in
turn, the template sources that source needs. It may not appear in a `.slh`
header, and one file may not import the same header both ways.

---

## C interop

Declare a C-linked foreign function with `= import;` — no slids body, bare C
symbol, C ABI:

```
int32 printf(uint8^ fmt, ...) = import;
uint8^ malloc(int64 size) = import;

int32 main() {
    printf("Value: %d\n", 42);
    return 0;
}
```

Group foreign declarations inside a namespace via an `import { ... }` block —
every `;`-terminated declaration in the block becomes a foreign import:

```
Posix {
    import {
        int32 read(int32 fd, uint8^ buf, int64 n);
        int32 write(int32 fd, uint8^ buf, int64 n);
    }
}
```

The shorthand `Name import { ... }` desugars to `Name { import { ... } }`.

Link C libraries via the build (`-lm`, etc.); there is no in-language `link`
directive.

---

## sizeof

`sizeof(x)` returns the size in bytes of a type or expression as an `intptr`.

```
sizeof(char)       // 1
sizeof(int)        // 4
sizeof(int64)      // 8
sizeof(intptr)     // 8  (on 64-bit platforms)
sizeof(float32)    // 4
sizeof(float64)    // 8
sizeof(void^)      // 8  (any pointer or iterator)
sizeof(char[])     // 8
```

**Variable:**
```
int32 x;
sizeof(x)          // 4 — uses the declared type of x
```

**Stack array:**
```
char buf[256];
sizeof(buf)        // 256 — total bytes (elements × element size)
```

**Slid (struct) type:**
```
Vec3(float32 x_, float32 y_, float32 z_) {}

sizeof(Vec3)       // 12
Vec3 v;
sizeof(v)          // 12
```

**String literal:**
```
sizeof("hello")    // 5 — byte length, not including the null terminator
```

**Address-of expression:**
```
int32 x;
sizeof(^x)         // 8 — size of a pointer, not of the pointed-to type
```

`sizeof` is evaluated at compile time for all primitive and pointer types. For slid types it uses the LLVM `getelementptr null, 1` / `ptrtoint` pattern, which the optimizer folds to a constant.

---

## Stringification

Compile-time operators that produce `char[]` string literals from code structure.

### `##name(x)` — variable name

Returns the name of `x` as a string literal.

```
int some_var = 42;
char[] n = ##name(some_var);   // "some_var"
```

### `##type(x)` — variable type

Returns the declared type of `x` as a string literal.

```
int some_var = 42;
float64 f = 3.14;
char[] t1 = ##type(some_var);  // "int"
char[] t2 = ##type(f);         // "float64"
```

### `##line` — source line

Returns the current source line number as a string literal.

```
char[] ln = ##line;            // e.g. "42"
```

### `##file` — source filename

Returns the base filename of the source file being compiled.

```
char[] f = ##file;             // e.g. "main.sl"
```

### `##func` — enclosing function name

Returns the name of the function or method containing the expression.

```
char[] fn = ##func;            // e.g. "main"
```

### `##date` and `##time` — compilation timestamp

Returns the date and time at which the compiler ran, in the same format as C's `__DATE__` and `__TIME__`.

```
char[] d = ##date;             // e.g. "Apr 25 2026"
char[] tm = ##time;            // e.g. "15:30:55"
```

### `#x` — introspection tuple

Desugars to a 3-tuple `(##type(x), ##name(x), ^x)`:
- `##type(x)` — the declared type of `x` as `char[]`
- `##name(x)` — the variable name as `char[]`
- `^x` — the address of `x`, typed `T^`

The third element is a pointer rather than a value so a single tuple shape carries primitives ( `int`, `float64`, … ) and class objects uniformly. The `dump` template dereferences it to read the value.

```
void dump<T>( (char[], char[], T^)^ tuple );

int x = 42;
dump(#x);              // prints: int x=42
```

The operand of `#` must be a simple variable name. `##name` and `##type` have the same restriction.

---

## Comments

```
// line comment goes to the end of the line.

/*
multi-line block comment.
*/

/*
block comments may be nested to any depth.
    /* like this one. */
block comments must be closed before the end of the file.
*/

/*
you can mix them if you're sadistic enough.
a word is in a comment if it is between:
1. the // and the end of line.
2. the /* and the */.
*/

/* only in block comment. // in both. */ only in line comment.
```

---

## Complete example

```
import std.io;

Counter(int value_ = 0) {
    void increment() {
        value_ += 1;
    }

    int getValue() {
        return value_;
    }
}

void Counter:decrement() {
    value_ -= 1;
}

Counter {
    void reset() {
        value_ = 0;
    }
}

int32 main() {
    Counter c;

    for (int i : 0..5) {
        c.increment();
    }

    c.decrement();

    print("Final value: ");
    print(c.getValue());
    print("\n");

    return 0;
}
```
