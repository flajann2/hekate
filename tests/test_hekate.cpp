#include <hekate/hekate>

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <vector>

using namespace hekate;

namespace {

  /// Runs the cli, capturing stdout/stderr.
  struct run_result {
    int rc;
    std::string out, err;
  };

  run_result run(cli &app, main_args_t args, bool callbacks = true) {
    std::ostringstream out, err;
    int rc = app(std::span<const std::string>(args), callbacks, out, err);
    return {rc, out.str(), err.str()};
  }

  cli make_app(std::vector<std::string> *trace = nullptr) {
    return cli("app", [trace](cmd &c) {
      c << opt<type::flag>("-a", "--all", "All")
        << opt<type::flag>("-v", "--verbose", "Verbose")
        << opt<type::numeric>("-n", "--count", "Count")
        << param<type::string, 0, 1>("label", "Label")
        << cmd("fly",
               [trace](cmd &c) {
                 c << opt<type::flag>("--fast", "Fast")
                   << cmd("through",
                          [trace](cmd &c) {
                            c << opt<type::unitary>("--speed", "Speed")
                              << param<type::string, 1>("comments", "C")
                              << [trace](cmd &c) {
                                   if (trace) trace->push_back(c.path());
                                 };
                          });
               },
               [trace](cmd &c) {
                 if (trace) trace->push_back(c.path());
               })
        << cmd("walk", [](cmd &c) {
             c << opt<type::numeric>("--stride", "Stride")
               << cmd("through", [](cmd &c) {
                    c << param<type::string, 1>("comments", "C");
                  });
           })
        << [trace](cmd &c) {
             if (trace) trace->push_back(c.path());
           };
    });
  }

  const cmd &leaf(const cmd &c) {
    const cmd *p = &c;
    while (p->selected()) p = p->selected();
    return *p;
  }

} // namespace

// --- the original bug: parent re-parsed the child's tokens ---------------

TEST(Nesting, ParentDoesNotReparseChildTokens) {
  std::vector<std::string> trace;
  auto app = make_app(&trace);
  auto r = run(app, {"-a", "fly", "--fast", "through", "--speed", "10",
                     "hello"});
  ASSERT_EQ(r.rc, 0) << r.err;
  EXPECT_TRUE(app.args().empty()); // "hello" must not land in the root
  EXPECT_EQ(trace, (std::vector<std::string>{"app", "app fly",
                                             "app fly through"}));
  const cmd &t = leaf(app);
  EXPECT_EQ(t.path(), "app fly through");
  ASSERT_EQ(t.params(0).size(), 1u);
  EXPECT_EQ(t.params(0)[0], "hello");
}

TEST(Nesting, SameNameUnderDifferentParents) {
  auto app = make_app();
  ASSERT_EQ(run(app, {"walk", "--stride", "2", "through", "x"}).rc, 0);
  EXPECT_EQ(leaf(app).path(), "app walk through");
  ASSERT_EQ(run(app, {"fly", "through", "y"}).rc, 0);
  EXPECT_EQ(leaf(app).path(), "app fly through");
}

TEST(Nesting, ArbitraryDepth) {
  constexpr int depth = 200;
  std::function<void(cmd &, int)> build = [&](cmd &c, int d) {
    c << opt<type::flag>("--x" + std::to_string(d), "flag at this depth");
    if (d < depth)
      c << cmd("l" + std::to_string(d + 1),
               [&, d](cmd &c) { build(c, d + 1); });
    else
      c << param<type::string, 1, 1>("leaf", "Leaf arg");
  };
  cli app("deep", [&](cmd &c) { build(c, 0); });

  main_args_t args;
  for (int d = 1; d <= depth; ++d) {
    args.push_back("l" + std::to_string(d));
    args.push_back("--x" + std::to_string(d / 2)); // an ancestor's flag
  }
  args.push_back("bottom");

  ASSERT_EQ(run(app, args).rc, 0);
  const cmd &l = leaf(app);
  EXPECT_EQ(l.name(), "l" + std::to_string(depth));
  EXPECT_EQ(l.params(0)[0], "bottom");
  EXPECT_TRUE(l.flag("--x0")); // root flag visible from the leaf
  EXPECT_TRUE(l.flag("--x100"));
  EXPECT_FALSE(l.flag("--x199"));
}

TEST(Nesting, MovedTreeKeepsParentLinks) {
  cmd sub("sub", [](cmd &c) { c << cmd("leaf", {}, [](cmd &) {}); });
  cmd moved(std::move(sub));
  cli app("app");
  app << std::move(moved);
  ASSERT_EQ(run(app, {"sub", "leaf"}).rc, 0);
  EXPECT_EQ(leaf(app).path(), "app sub leaf");
}

// --- state must not leak between parses --------------------------------

TEST(Reuse, ResultsAndCallbacksResetBetweenRuns) {
  std::vector<std::string> trace;
  auto app = make_app(&trace);
  ASSERT_EQ(run(app, {"-a", "fly", "through", "x"}).rc, 0);
  trace.clear();
  ASSERT_EQ(run(app, {}).rc, 0);
  EXPECT_EQ(trace, std::vector<std::string>{"app"});
  EXPECT_FALSE(app.flag("--all"));
  EXPECT_EQ(app.selected(), nullptr);
}

// --- options -------------------------------------------------------------

TEST(Options, LongShortGroupedAndAttached) {
  auto app = make_app();
  ASSERT_EQ(run(app, {"-avv", "-n3"}, false).rc, 0);
  EXPECT_TRUE(app.flag("all"));
  EXPECT_EQ(app.count("-v"), 2u);
  EXPECT_EQ(app.number("--count"), 3.0);

  ASSERT_EQ(run(app, {"--count=4.5"}, false).rc, 0);
  EXPECT_EQ(app.number("count"), 4.5);
  ASSERT_EQ(run(app, {"-n=-2"}, false).rc, 0);
  EXPECT_EQ(app.number("count"), -2.0);
  ASSERT_EQ(run(app, {"--count", "-7"}, false).rc, 0);
  EXPECT_EQ(app.number("count"), -7.0);
}

TEST(Options, NegatedFlag) {
  auto app = make_app();
  ASSERT_EQ(run(app, {"--all", "--no-all"}, false).rc, 0);
  EXPECT_TRUE(app.has("--all"));
  EXPECT_FALSE(app.flag("--all"));
}

TEST(Options, RepeatedValues) {
  cli app("app", [](cmd &c) { c << opt<type::string>("-I", "Include"); });
  ASSERT_EQ(run(app, {"-I", "a", "-Ib", "-I=c"}, false).rc, 0);
  auto v = app.values("-I");
  EXPECT_EQ(std::vector<std::string>(v.begin(), v.end()),
            (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_EQ(app.value("I"), "c");
}

TEST(Options, Unitary) {
  auto app = make_app();
  ASSERT_EQ(run(app, {"fly", "through", "--speed=10.4ms", "x"}).rc, 0);
  EXPECT_EQ(leaf(app).unitary("--speed"), (unitary_value{10.4, "ms"}));
  ASSERT_EQ(run(app, {"fly", "through", "--speed", "3", "x"}).rc, 0);
  EXPECT_EQ(leaf(app).unitary("--speed"), (unitary_value{3, ""}));
}

TEST(Options, AncestorOptionsAfterSubcommand) {
  auto app = make_app();
  ASSERT_EQ(run(app, {"fly", "through", "x", "--all"}).rc, 0);
  EXPECT_TRUE(app.flag("--all"));
}

TEST(Options, ChildOptionNotAcceptedByParent) {
  auto app = make_app();
  auto r = run(app, {"--fast", "fly"});
  EXPECT_EQ(r.rc, 2);
  EXPECT_NE(r.err.find("unknown option '--fast'"), std::string::npos);
}

TEST(Options, Required) {
  cli app("app", [](cmd &c) {
    c << opt<type::string, qual::required>("-o", "--output", "Out");
  });
  auto r = run(app, {});
  EXPECT_EQ(r.rc, 2);
  EXPECT_NE(r.err.find("missing required option '--output'"),
            std::string::npos);
  EXPECT_EQ(run(app, {"-o", "f"}).rc, 0);
}

TEST(Options, Errors) {
  auto app = make_app();
  EXPECT_EQ(run(app, {"--nope"}).rc, 2);
  EXPECT_EQ(run(app, {"-ax"}).rc, 2);              // unknown in group
  EXPECT_EQ(run(app, {"--count"}).rc, 2);          // missing value
  EXPECT_EQ(run(app, {"--count", "abc"}).rc, 2);   // not a number
  EXPECT_EQ(run(app, {"--count", "1x"}).rc, 2);    // trailing junk
  EXPECT_EQ(run(app, {"--all=yes"}).rc, 2);        // flag with value
  EXPECT_EQ(run(app, {"--no-count"}).rc, 2);       // --no- only for flags
}

TEST(Options, QueryingUndefinedOptionIsProgrammerError) {
  auto app = make_app();
  ASSERT_EQ(run(app, {}, false).rc, 0);
  EXPECT_THROW((void)app.flag("--typo"), std::invalid_argument);
}

// --- positionals ---------------------------------------------------------

TEST(Params, DistributionRespectsMinimums) {
  cli app("cp", [](cmd &c) {
    c << param<type::string, 1>("src", "Sources")
      << param<type::string, 1, 1>("dst", "Destination");
  });
  ASSERT_EQ(run(app, {"a", "b", "c", "d"}).rc, 0);
  EXPECT_EQ(app.params(0).size(), 3u);
  ASSERT_EQ(app.params(1).size(), 1u);
  EXPECT_EQ(app.params(1)[0], "d");
  EXPECT_EQ(run(app, {"a"}).rc, 2);
}

TEST(Params, TooManyAndTyped) {
  cli app("app", [](cmd &c) { c << param<type::numeric, 1, 2>("n", "N"); });
  EXPECT_EQ(run(app, {"1", "2", "3"}).rc, 2);
  EXPECT_EQ(run(app, {"one"}).rc, 2);
  ASSERT_EQ(run(app, {"-1.5"}).rc, 0); // negative number is positional
  EXPECT_EQ(app.params(0)[0], "-1.5");
}

TEST(Params, DoubleDashAndLoneDash) {
  auto app = make_app();
  ASSERT_EQ(run(app, {"--", "fly"}).rc, 0); // "fly" is now a label
  EXPECT_EQ(app.selected(), nullptr);
  EXPECT_EQ(app.params(0)[0], "fly");
  ASSERT_EQ(run(app, {"-"}).rc, 0);
  EXPECT_EQ(app.params(0)[0], "-");
}

TEST(Params, NoParamsMeansNoPositionals) {
  cli app("app", [](cmd &c) { c << opt<type::flag>("-x", "X"); });
  EXPECT_EQ(run(app, {"stray"}).rc, 2);
}

// --- commands --------------------------------------------------------------

TEST(Commands, MissingSubcommand) {
  cli app("git", [](cmd &c) { c << cmd("commit", {}, [](cmd &) {}); });
  auto r = run(app, {});
  EXPECT_EQ(r.rc, 2);
  EXPECT_NE(r.err.find("expected a sub-command"), std::string::npos);
}

TEST(Commands, ExitCodeFromCallback) {
  cli app("app", {}, [](cmd &) { return 7; });
  EXPECT_EQ(run(app, {}).rc, 7);
}

TEST(Commands, DefinitionErrors) {
  EXPECT_THROW(opt<type::flag>("all", "no dash name"), std::invalid_argument);
  EXPECT_THROW(opt<type::flag>("-ab"), std::invalid_argument);
  EXPECT_THROW(opt<type::flag>("-a", "one", "two"), std::invalid_argument);
  EXPECT_THROW(cmd("-bad"), std::invalid_argument);
  cli app("app");
  app << opt<type::flag>("-a", "A");
  EXPECT_THROW(app << opt<type::flag>("-a", "--again", "A"), std::logic_error);
  app << cmd("x");
  EXPECT_THROW(app << cmd("x"), std::logic_error);
}

// --- help ----------------------------------------------------------------

TEST(Help, ShowsHelpForTheRightLevel) {
  std::vector<std::string> trace;
  auto app = make_app(&trace);
  auto r = run(app, {"fly", "through", "--help"});
  EXPECT_EQ(r.rc, 0);
  EXPECT_TRUE(trace.empty()); // callbacks don't run
  EXPECT_NE(r.out.find("Usage: app fly through [options] <comments>..."),
            std::string::npos)
      << r.out;
  EXPECT_NE(r.out.find("--speed <number[unit]>"), std::string::npos);

  r = run(app, {"-h"});
  EXPECT_NE(r.out.find("Commands:"), std::string::npos);
  EXPECT_NE(r.out.find("fly"), std::string::npos);
  EXPECT_NE(r.out.find("--all  "), std::string::npos);
}

TEST(Help, UserCanOverrideHelp) {
  cli app("app", [](cmd &c) { c << opt<type::flag>("-h", "--host", "Host"); });
  ASSERT_EQ(run(app, {"-h"}, false).rc, 0);
  EXPECT_TRUE(app.flag("--host"));
}

TEST(Main, ArgcArgv) {
  cli app("", [](cmd &c) { c << param<type::string>("w", "W"); });
  const char *argv[] = {"/usr/bin/tool", "a", "b", nullptr};
  EXPECT_EQ(app(3, argv), 0);
  EXPECT_EQ(app.name(), "tool");
  EXPECT_EQ(app.params(0).size(), 2u);
  cli empty;
  EXPECT_EQ(empty(0, nullptr), 0); // argc == 0 must not touch argv[0]
}

namespace {
  cli make_defaults_app() {
    return cli("app", [](cmd &c) {
      c << opt<type::numeric>("-n", "--count", "Count").defaults_to(3)
        << opt<type::string>("-o", "--output", "Output").defaults_to("out.txt")
        << opt<type::unitary>("--delay", "Delay").defaults_to("10ms")
        << opt<type::string>("-I", "Include").defaults_to("/usr/include")
        << opt<type::flag>("--color", "Colour").defaults_to(true)
        << opt<type::flag>("--quiet", "Quiet")
        << opt<type::numeric>("--plain", "No default")
        << cmd("sub", [](cmd &c) {
             c << opt<type::numeric>("--rate", "Rate").defaults_to(0.5);
           })
        << [](cmd &) {}; // sub-command optional
    });
  }
} // namespace

TEST(Defaults, UsedWhenOptionNotGiven) {
  auto app = make_defaults_app();
  ASSERT_EQ(run(app, {}, false).rc, 0);
  EXPECT_EQ(app.number("count"), 3.0);
  EXPECT_EQ(app.value("-o"), "out.txt");
  EXPECT_EQ(app.unitary("delay"), (unitary_value{10.0, "ms"}));
  EXPECT_TRUE(app.flag("color"));
  EXPECT_FALSE(app.flag("quiet"));
  EXPECT_EQ(app.number("plain"), std::nullopt);
  // defaults are not "given"
  EXPECT_FALSE(app.has("count"));
  EXPECT_EQ(app.count("count"), 0u);
  EXPECT_FALSE(app.has("color"));
}

TEST(Defaults, OverriddenByCommandLine) {
  auto app = make_defaults_app();
  ASSERT_EQ(run(app, {"-n", "7", "--output=x.txt", "--delay", "2s",
                      "--no-color"}, false).rc, 0);
  EXPECT_EQ(app.number("count"), 7.0);
  EXPECT_EQ(app.value("output"), "x.txt");
  EXPECT_EQ(app.unitary("delay"), (unitary_value{2.0, "s"}));
  EXPECT_FALSE(app.flag("color"));
  EXPECT_TRUE(app.has("count"));
}

TEST(Defaults, RepeatableValues) {
  auto app = make_defaults_app();
  ASSERT_EQ(run(app, {}, false).rc, 0);
  ASSERT_EQ(app.values("-I").size(), 1u);
  EXPECT_EQ(app.values("-I")[0], "/usr/include");
  ASSERT_EQ(run(app, {"-I", "a", "-I", "b"}, false).rc, 0);
  ASSERT_EQ(app.values("-I").size(), 2u); // default is replaced, not added
  EXPECT_EQ(app.values("-I")[0], "a");
}

TEST(Defaults, ResetBetweenRuns) {
  auto app = make_defaults_app();
  ASSERT_EQ(run(app, {"-n", "9"}, false).rc, 0);
  ASSERT_EQ(run(app, {}, false).rc, 0);
  EXPECT_EQ(app.number("count"), 3.0);
}

TEST(Defaults, VisibleFromSubcommands) {
  auto app = make_defaults_app();
  ASSERT_EQ(run(app, {"sub"}, false).rc, 0);
  const cmd *sub = app.selected();
  ASSERT_NE(sub, nullptr);
  EXPECT_EQ(sub->number("rate"), 0.5);
  EXPECT_EQ(sub->number("count"), 3.0); // ancestor's default
}

TEST(Defaults, ShownInHelp) {
  auto app = make_defaults_app();
  auto r = run(app, {"--help"});
  EXPECT_NE(r.out.find("Count (default: 3)"), std::string::npos);
  EXPECT_NE(r.out.find("Output (default: out.txt)"), std::string::npos);
  EXPECT_NE(r.out.find("Delay (default: 10ms)"), std::string::npos);
  EXPECT_NE(r.out.find("(default: on)"), std::string::npos);
  EXPECT_EQ(r.out.find("No default (default"), std::string::npos);
}

TEST(Defaults, CheckedAgainstType) {
  EXPECT_THROW(opt<type::numeric>("-n", "N").defaults_to("lots"),
               std::invalid_argument);
  EXPECT_THROW(opt<type::unitary>("-d", "D").defaults_to("fast"),
               std::invalid_argument);
  EXPECT_NO_THROW(opt<type::unitary>("-d", "D").defaults_to(4.5));
  EXPECT_NO_THROW(
      opt<type::unitary>("-d", "D").defaults_to(unitary_value{4.5, "ms"}));
  EXPECT_NO_THROW(opt<type::numeric>("-n", "N").defaults_to("-2.5"));
  // Compile-time errors (uncomment to check):
  //   opt<type::string, qual::required>("-o", "O").defaults_to("x");
  //   opt<type::string>("-o", "O").defaults_to(3);
  //   opt<type::numeric>("-n", "N").defaults_to(true);
  //   opt<type::flag>("-f", "F").defaults_to("yes");
}

namespace {
  std::vector<std::string> words_of(const completion_result &r) {
    std::vector<std::string> w;
    for (const auto &[word, desc] : r.items) w.push_back(word);
    return w;
  }

  using sv = std::vector<std::string>;
} // namespace

TEST(Completion, SubcommandsAtEachLevel) {
  auto app = make_app();
  EXPECT_EQ(words_of(app.complete(sv{""})), (sv{"fly", "walk"}));
  EXPECT_EQ(words_of(app.complete(sv{"f"})), (sv{"fly"}));
  EXPECT_EQ(words_of(app.complete(sv{"fly", ""})), (sv{"through"}));
  EXPECT_EQ(words_of(app.complete(sv{"walk", "th"})), (sv{"through"}));
}

TEST(Completion, OptionsIncludeAncestorsAndHelp) {
  auto app = make_app();
  auto w = words_of(app.complete(sv{"fly", "through", "--"}));
  EXPECT_EQ(w, (sv{"--speed", "--fast", "--all", "--verbose", "--count",
                   "--help"}));
  auto r = app.complete(sv{"fly", "--f"});
  ASSERT_EQ(r.items.size(), 1u);
  EXPECT_EQ(r.items[0].first, "--fast");
  EXPECT_EQ(r.items[0].second, "Fast");
}

TEST(Completion, NegatedFlagsOnlyWhenAskedFor) {
  auto app = make_app();
  EXPECT_EQ(words_of(app.complete(sv{"--no-"})),
            (sv{"--no-all", "--no-verbose"}));
  for (const auto &w : words_of(app.complete(sv{"--"})))
    EXPECT_FALSE(w.starts_with("--no-"));
}

TEST(Completion, OptionValues) {
  cli app("app", [](cmd &c) {
    c << opt<type::string>("-o", "--output", "Out")
      << opt<type::numeric>("-n", "Count") << cmd("sub", [](cmd &) {});
  });
  // a string value: file names; a number: nothing
  EXPECT_TRUE(app.complete(sv{"--output", ""}).files);
  EXPECT_TRUE(app.complete(sv{"-o", "ma"}).files);
  auto r = app.complete(sv{"-n", ""});
  EXPECT_FALSE(r.files);
  EXPECT_TRUE(r.items.empty());
  // values already given are skipped, not taken for sub-commands
  EXPECT_EQ(words_of(app.complete(sv{"-o", "sub", ""})), (sv{"sub"}));
  EXPECT_EQ(words_of(app.complete(sv{"-osub", "s"})), (sv{"sub"}));
  EXPECT_EQ(words_of(app.complete(sv{"--output=x", "s"})), (sv{"sub"}));
}

TEST(Completion, ParametersGetFileNames) {
  auto app = make_app();
  // "through" has a string param and no sub-commands
  auto r = app.complete(sv{"fly", "through", ""});
  EXPECT_TRUE(r.files);
  EXPECT_TRUE(r.items.empty());
  // after "--" only positionals: no sub-commands, no options
  r = app.complete(sv{"--", "-"});
  EXPECT_TRUE(r.items.empty());
  // a full param takes no more
  cli one("one", [](cmd &c) { c << param<type::string, 1, 1>("f", "F"); });
  EXPECT_TRUE(one.complete(sv{""}).files);
  EXPECT_FALSE(one.complete(sv{"a", ""}).files);
}

namespace {
  cli make_completing_app(int *ran) {
    return cli("app", [ran](cmd &c) {
      c << opt<type::string, qual::required>("-o", "Out") << completions()
        << cmd("go", [](cmd &) {}) << [ran](cmd &) { ++*ran; };
    });
  }
} // namespace

TEST(Completion, CompletionsSubcommand) {
  int ran = 0;
  auto app = make_completing_app(&ran);
  EXPECT_EQ(words_of(app.complete(sv{"completions", ""})),
            (sv{"bash", "fish", "zsh"}));
  // stands alone: no root callback, required -o not needed
  EXPECT_EQ(run(app, {"completions", "fish"}).rc, 0);
  EXPECT_EQ(ran, 0);
  EXPECT_EQ(run(app, {"completions", "nushell"}).rc, 2);
  // the root still requires -o otherwise
  EXPECT_EQ(run(app, {"go"}).rc, 2);
}

TEST(Completion, CompleteRequestNeedsCompletionsEnabled) {
  int ran = 0;
  auto app = make_completing_app(&ran);
  auto r = run(app, {"__complete", "g"});
  EXPECT_EQ(r.rc, 0);
  EXPECT_EQ(r.out, ":words\ngo\n");
  r = run(app, {"__complete", "-"});
  EXPECT_NE(r.out.find("-o\tOut\n"), std::string::npos);
  EXPECT_EQ(ran, 0);

  // without completions(), "__complete" is an ordinary argument
  auto plain = make_app();
  r = run(plain, {"__complete"}, false);
  EXPECT_EQ(r.rc, 0);
  EXPECT_EQ(plain.params(0)[0], "__complete");
}

TEST(Completion, Scripts) {
  cli app("my-tool", [](cmd &c) { c << completions(); });
  auto fish = app.completion_script(shell::fish);
  EXPECT_NE(fish.find("complete -c my-tool -f -a '(__my_tool_complete)'"),
            std::string::npos);
  auto bash = app.completion_script(shell::bash);
  EXPECT_NE(bash.find("complete -o filenames -F _my_tool_complete my-tool"),
            std::string::npos);
  auto zsh = app.completion_script(shell::zsh);
  EXPECT_TRUE(zsh.starts_with("#compdef my-tool\n"));
  EXPECT_NE(zsh.find("compdef _my_tool my-tool"), std::string::npos);
  for (const auto *s : {&fish, &bash, &zsh})
    EXPECT_NE(s->find("my-tool __complete"), std::string::npos);
}
