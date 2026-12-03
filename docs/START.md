# Start here

This page teaches the small core of Kith. Everything on it works the same way
on Windows and Linux, and every program is short enough to read in a few
seconds. The full reference is [LANGUAGE.md](LANGUAGE.md); you do not need it
yet.

Save a program in a file that ends with `.kth` and run it:

```
kith run hello.kth
```

## Hello

```kith
output.line("Hello, Kith!")
```

## Names and values

A name gets a value with `=`. Text goes in quotes. Put a value inside text
with `{ }`.

```kith
name = "Ada"
age = 36
price = 2.5
output.line("{name} is {age} years old")
output.line("Two cakes cost {price * 2:.2}")
age = age + 1
output.line("Next year: {age}")
```

```
Ada is 36 years old
Two cakes cost 5.00
Next year: 37
```

- Whole numbers (`36`) and decimal numbers (`2.5`) are different kinds.
  `7 / 2` is `3`, because dividing two whole numbers gives a whole number.
- `{price * 2:.2}` shows exactly two digits after the point. Without `:.2` a
  decimal number shows the shortest text for its value, such as `5.0`.

## Choosing

```kith
score = 72
if score >= 90 {
    output.line("great")
} elif score >= 50 {
    output.line("passed")
} else {
    output.line("try again")
}
```

It is `elif`, not `else if`. Compare with `==`, `!=`, `<`, `<=`, `>` and `>=`;
combine with `&&` (and) and `||` (or).

## Repeating

```kith
for i = 1 to 4 {
    output.line("round {i}")
}

total = 0
for n in [10, 20, 30] {
    total = total + n
}
output.line("total: {total}")

count = 3
while count > 0 {
    output.line(count)
    count = count - 1
}
```

`for i = 1 to 4` counts 1, 2, 3 and stops before 4.

## Functions

```kith
func area(width, height) {
    return width * height
}

func greet(name) {
    output.line("Hello, {name}!")
}

greet("Ada")
output.line("area: {area(3, 4)}")
```

Write functions at the top of the file and the rest of the program below
them.

## Lists

```kith
fruits = ["apple", "pear"]
fruits.push("fig")
output.line("{fruits.length} fruits, first is {fruits[0]}")
for fruit in fruits {
    output.line(fruit)
}
fruits[1] = "plum"
output.line(fruits)
```

The first item is number `0`. Asking for a number that is not in the list
stops the program with the file and line, so mistakes do not go unnoticed.

Text works the same way for reading one character: `name[0]` is the first
letter, and `for letter in name` walks every character.

## Maps

A map finds a value by its key.

```kith
ages = {"Ada": 36, "Linus": 54}
ages["Grace"] = 45
output.line("Ada is {ages["Ada"]}")
if ages.has("Linus") {
    output.line("Linus is {ages["Linus"]}")
}
for name in ages.keys() {
    output.line("{name}: {ages[name]}")
}
```

## Your own kinds of values

A `struct` groups values that belong together.

```kith
struct Pet {
    name
    age
}

rex = Pet("Rex", 3)
output.line("{rex.name} is {rex.age}")
rex.age = rex.age + 1
output.line(rex)
```

## Reading input

```kith
word = input.line()
output.line("you typed: {word}")
```

## Where next

When these feel easy, the rest of Kith is there when you need it. Each topic
is in [LANGUAGE.md](LANGUAGE.md):

- default and named arguments, methods on structs, enums
- `{value:>8}` and other ways to format text
- files, the network and other programs
- `together`, which runs the rounds of a loop on every core at once
- raw memory, `process` and `draw`, for special programs
