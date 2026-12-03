// Default values for options.
//
// An option declared with .defaults_to(...) always has a value: the one
// given on the command line, or else the default. The default is
// checked against the option's type when the parser is built, and is
// shown in --help.

#include <hekate/hekate>

#include <format>
#include <iostream>

using namespace hekate;

int main(int argc, char **argv) {
  cli app("defaults", [](cmd &c) {
    c << about("Render a file, showing how option defaults work.")

      // numeric: a number, or a string holding one
      << opt<type::numeric>("-j", "--jobs", "Parallel jobs").defaults_to(4)
      << opt<type::numeric>("--scale", "Scale factor").defaults_to(1.5)

      // string
      << opt<type::string>("-o", "--output", "Output file")
             .defaults_to("out.png")

      // unitary: a string such as "250ms", or a unitary_value
      << opt<type::unitary>("--timeout", "Give up after this long")
             .defaults_to("30s")
      << opt<type::unitary>("--margin", "Page margin")
             .defaults_to(unitary_value{2.5, "cm"})

      // flag: on by default, switched off with --no-color
      << opt<type::flag>("--color", "Coloured output").defaults_to(true)

      // repeatable: the default stands alone until a value is given,
      // then the given values replace it
      << opt<type::string>("-I", "--include", "Search path")
             .defaults_to("/usr/share/render")

      // no default: an empty optional when not given
      << opt<type::string>("--title", "Title")

      << param<type::string, 1, 1>("input", "File to render")

      << [](cmd &c) {
           // Values with a default can be dereferenced directly.
           auto timeout = *c.unitary("timeout");
           auto margin = *c.unitary("margin");
           std::cout << std::format("input   {}\n", c.params(0)[0])
                     << std::format("jobs    {}\n", *c.number("jobs"))
                     << std::format("scale   {}\n", *c.number("scale"))
                     << std::format("output  {}\n", *c.value("output"))
                     << std::format("timeout {}{}\n", timeout.value,
                                    timeout.unit)
                     << std::format("margin  {}{}\n", margin.value,
                                    margin.unit)
                     << std::format("color   {}\n", c.flag("color"));
           std::cout << "include";
           for (const auto &dir : c.values("include")) std::cout << ' ' << dir;
           std::cout << '\n';
           // Without a default, check before use.
           std::cout << std::format("title   {}\n",
                                    c.value("title").value_or("(none)"));
           // has() and count() report only what was typed, so you can
           // still tell a default from an explicit value.
           std::cout << std::format("--jobs given explicitly: {}\n",
                                    c.has("jobs"));
         };
  });

  if (argc <= 1) {
    std::cout << "*** all defaults:\n";
    app(main_args_t{"map.svg"});
    std::cout << "\n*** some overridden:\n";
    app(main_args_t{"map.svg", "-j8", "--no-color", "--timeout=2min", "-I",
                    "./a", "-I", "./b", "--title", "Map"});
    std::cout << "\n*** help:\n";
    app(main_args_t{"--help"});
    return 0;
  }
  return app(argc, argv);
}
