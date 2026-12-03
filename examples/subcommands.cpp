#include <hekate/hekate>

#include <format>
#include <iostream>

using namespace hekate;

// The "through" command is shared by "walk" and "fly"; a build function
// can be reused anywhere in the tree.
void through(cmd &c) {
  c << about("Move through something")
    << opt<type::unitary>("--speed", "Speed of movement, e.g. 10.4ms")
           .defaults_to("5km/h")
    << param<type::string, 1>("comments", "Comments")
    << [](cmd &c) {
         std::cout << std::format("[{}] comments:", c.path());
         for (const auto &s : c.params(0)) std::cout << ' ' << s;
         std::cout << '\n';
         // --speed has a default, so there is always a value
         auto sp = *c.unitary("--speed");
         std::cout << std::format("  speed {} '{}'{}\n", sp.value, sp.unit,
                                  c.has("--speed") ? "" : " (default)");
         // options of ancestors are visible here too
         std::cout << std::format("  --all from root: {}\n", c.flag("--all"));
       };
}

int main(int argc, char **argv) {
  cli app("subcommands", [](cmd &c) {
    c << about("Demonstrates nested sub-commands.")
      << opt<type::flag>("-a", "--all", "Newton's Inspiration")
      << opt<type::flag>("-b", "--beta_mode", "For testing")
      << opt<type::flag>("-f", "Force the situation")
      << opt<type::numeric>("-n", "--count", "How many times to repeat")
             .defaults_to(1)
      << param<type::string, 0, 1>("label", "Label to use")

      // "subcommands completions fish | source" enables tab completion
      << completions()

      << cmd("walk",
             [](cmd &c) {
               c << about("Walk somewhere")
                 << opt<type::numeric>("--stride", "Stride length")
                        .defaults_to(0.75)
                 << cmd("through", through);
             })

      << cmd("fly",
             [](cmd &c) {
               c << about("Fly somewhere")
                 << opt<type::flag>("--fast", "Rapid movement")
                 << cmd("through", through);
             },
             [](cmd &c) {
               std::cout << std::format("[{}] fast={}\n", c.path(),
                                        c.flag("--fast"));
             })

      << [](cmd &c) {
           std::cout << std::format("[{}] all={} force={} count={}\n",
                                    c.path(), c.flag("all"), c.flag("-f"),
                                    *c.number("count"));
         };
  });

  if (argc <= 1) {
    std::cout << "*** walk:\n";
    app(main_args_t{"-a", "-f", "walk", "--stride", "3", "through", "--speed",
                    "10", "over", "there"});
    std::cout << "\n*** walk, with defaults for --count and --speed:\n";
    app(main_args_t{"walk", "through", "slowly"});
    std::cout << "\n*** fly:\n";
    app(main_args_t{"-af", "-n3", "fly", "--fast", "through",
                    "--speed=200km/h", "they are birds you know"});
    std::cout << "\n*** help for fly through:\n";
    app(main_args_t{"fly", "through", "--help"});
    std::cout << "\n*** an error:\n";
    app(main_args_t{"fly", "through", "--speed", "fast", "x"});
    return 0;
  }
  return app(argc, argv);
}
