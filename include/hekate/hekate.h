#pragma once
/**
 * Hekate — a header-only command-line parser for C++23 with nested
 * sub-commands of arbitrary depth.
 *
 *   cli app("app",
 *           [](cmd &c) {
 *             c << opt<type::flag>("-v", "--verbose", "Talk more")
 *               << cmd("fly", [](cmd &c) {
 *                    c << opt<type::unitary>("--speed", "Speed of movement")
 *                      << param<type::string, 1>("comments", "Comments");
 *                  });
 *           });
 *   return app(argc, argv);
 */

#include <version>

#if !defined(__cpp_lib_expected) || !defined(__cpp_concepts) ||            \
    !__has_include(<format>)
#error "Hekate requires C++23 (std::expected, std::format, concepts)"
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <expected>
#include <format>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "version.h"

namespace hekate {

  /// Upper bound meaning "as many as are given".
  inline constexpr int unbounded = -1;

  /// Option / parameter value types.
  ///   base     raw string, no validation
  ///   numeric  floating-point number
  ///   string   string
  ///   flag     boolean switch, takes no value (supports --no-xxx)
  ///   unitary  number with an optional unit suffix, e.g. 10.4ms
  enum class type { base, numeric, string, flag, unitary };

  /// Qualifiers: optional is the default.
  enum class qual { required, optional };

  using main_args_t = std::vector<std::string>;

  /// A number with a unit suffix, e.g. "10.4ms" -> {10.4, "ms"}.
  struct unitary_value {
    double value = 0.0;
    std::string unit;
    bool operator==(const unitary_value &) const = default;
  };

  /// Thrown for bad user input on the command line.
  class parse_error : public std::runtime_error {
    std::string m_path;

  public:
    parse_error(const std::string &msg, std::string command_path)
        : std::runtime_error(msg), m_path(std::move(command_path)) {}
    /// e.g. "app fly through"
    const std::string &command_path() const noexcept { return m_path; }
  };

  class cmd;
  class cli;

  namespace detail {
    inline bool starts_with_dash(std::string_view s) {
      return !s.empty() && s.front() == '-';
    }

    inline std::string_view strip_dashes(std::string_view s) {
      while (!s.empty() && s.front() == '-') s.remove_prefix(1);
      return s;
    }

    inline bool is_negative_number(std::string_view s) {
      return s.size() >= 2 && s[0] == '-' &&
             (std::isdigit(static_cast<unsigned char>(s[1])) || s[1] == '.');
    }

    /// Parses the leading number of s; returns the number and how many
    /// characters were consumed.
    inline std::expected<std::pair<double, std::size_t>, std::string>
    leading_number(std::string_view s) {
      double v = 0.0;
      std::size_t skip = 0;
      // from_chars rejects a leading '+'; accept it ourselves.
      if (!s.empty() && s.front() == '+') skip = 1;
      std::size_t used = 0;
#if defined(__cpp_lib_to_chars)
      const char *first = s.data() + skip;
      auto [ptr, ec] = std::from_chars(first, s.data() + s.size(), v);
      if (ec != std::errc{}) used = 0;
      else used = static_cast<std::size_t>(ptr - first);
#else
      // Fallback for standard libraries without floating-point from_chars
      // (e.g. libc++ before 20). strtod is locale-dependent, so only
      // accept what from_chars would: digits, '.', exponent, sign.
      std::string tmp(s.substr(skip));
      if (!tmp.empty() && (tmp.front() == '-' || tmp.front() == '.' ||
                           std::isdigit(static_cast<unsigned char>(tmp.front())))) {
        errno = 0;
        char *end = nullptr;
        v = std::strtod(tmp.c_str(), &end);
        used = (errno == ERANGE) ? 0 : static_cast<std::size_t>(end - tmp.c_str());
        // strtod also parses hex, inf and nan; from_chars (general) does not
        if (tmp.find_first_of("xXnN") < used) used = 0;
      }
#endif
      if (used == 0)
        return std::unexpected(std::format("'{}' is not a number", s));
      return std::pair{v, skip + used};
    }

    inline std::expected<double, std::string> to_number(std::string_view s) {
      auto r = leading_number(s);
      if (!r) return std::unexpected(r.error());
      if (r->second != s.size())
        return std::unexpected(std::format("'{}' is not a number", s));
      return r->first;
    }

    inline std::expected<unitary_value, std::string>
    to_unitary(std::string_view s) {
      auto r = leading_number(s);
      if (!r)
        return std::unexpected(
            std::format("'{}' is not a number with an optional unit", s));
      return unitary_value{r->first, std::string(s.substr(r->second))};
    }

    /// Validates a value against its declared type.
    inline std::expected<void, std::string> check(type t, std::string_view v) {
      switch (t) {
      case type::numeric:
        if (auto r = to_number(v); !r) return std::unexpected(r.error());
        break;
      case type::unitary:
        if (auto r = to_unitary(v); !r) return std::unexpected(r.error());
        break;
      default:
        break;
      }
      return {};
    }

    inline std::string_view placeholder(type t) {
      switch (t) {
      case type::numeric: return "<number>";
      case type::unitary: return "<number[unit]>";
      default: return "<value>";
      }
    }

    struct option_spec {
      type kind = type::flag;
      qual q = qual::optional;
      std::vector<std::string> names; // "-a", "--all"
      std::string description;
      std::optional<std::string> fallback; // default value, if any
      bool flag_default = false;           // flags: on unless --no-xxx

      bool takes_value() const { return kind != type::flag; }

      bool matches(std::string_view query) const {
        const bool dashed = starts_with_dash(query);
        return std::ranges::any_of(names, [&](const std::string &n) {
          return dashed ? n == query : strip_dashes(n) == query;
        });
      }

      /// Longest name, used in messages ("--all" rather than "-a").
      const std::string &display_name() const {
        return *std::ranges::max_element(names, {}, &std::string::size);
      }
    };

    struct param_spec {
      type kind = type::string;
      int min = 0;
      int max = unbounded;
      std::string name;
      std::string description;

      std::string usage() const {
        std::string base = std::format("<{}>", name);
        if (max == unbounded || max > 1) base += "...";
        return min == 0 ? std::format("[{}]", base) : base;
      }
    };

    struct opt_result {
      std::size_t count = 0;   // times given (flags: -vvv -> 3)
      bool negated = false;    // --no-xxx was the last word on it
      std::vector<std::string> values;
    };

    template <typename F>
    concept void_callback = std::invocable<F, cmd &> &&
                            std::is_void_v<std::invoke_result_t<F, cmd &>>;
    template <typename F>
    concept int_callback =
        std::invocable<F, cmd &> &&
        std::convertible_to<std::invoke_result_t<F, cmd &>, int>;
  } // namespace detail

  /// An option: opt<type::flag>("-a", "--all", "Description").
  /// Every argument starting with '-' is a name; the (single) other
  /// argument, if any, is the description.
  template <type T, qual Q = qual::optional> class opt {
  public:
    detail::option_spec spec;

    template <std::convertible_to<std::string_view>... Args>
      requires(sizeof...(Args) >= 1)
    explicit opt(const Args &...args) {
      spec.kind = T;
      spec.q = Q;
      (add(std::string_view(args)), ...);
      if (spec.names.empty())
        throw std::invalid_argument(
            "hekate: an opt needs at least one name starting with '-'");
    }

    static constexpr type get_type() { return T; }
    static constexpr qual get_qual() { return Q; }

    /// Default value, used when the option is not given:
    ///   opt<type::numeric>("-n", "--count", "Count").defaults_to(3)
    ///   opt<type::string>("-o", "Output").defaults_to("out.txt")
    ///   opt<type::unitary>("--delay", "Delay").defaults_to("10ms")
    ///   opt<type::flag>("--color", "Colour output").defaults_to(true)
    /// The value is checked against the option's type when declared.
    opt &defaults_to(std::string_view v) {
      static_assert(T != type::flag,
                    "a flag defaults to true or false, not a string");
      static_assert(Q != qual::required,
                    "a required option cannot have a default");
      if (auto ok = detail::check(T, v); !ok)
        throw std::invalid_argument(
            std::format("hekate: bad default for option '{}': {}",
                        spec.display_name(), ok.error()));
      spec.fallback = std::string(v);
      return *this;
    }

    opt &defaults_to(const char *v) {
      return defaults_to(std::string_view(v));
    }

    template <typename N>
      requires(std::is_arithmetic_v<N> && !std::is_same_v<N, bool>)
    opt &defaults_to(N v) {
      static_assert(T == type::numeric || T == type::unitary,
                    "only numeric and unitary options take a number default");
      return defaults_to(
          std::string_view(std::format("{}", v)));
    }

    opt &defaults_to(const unitary_value &v) {
      static_assert(T == type::unitary,
                    "only unitary options take a unitary_value default");
      return defaults_to(
          std::string_view(std::format("{}{}", v.value, v.unit)));
    }

    opt &defaults_to(bool on) {
      static_assert(T == type::flag, "only flags take a bool default");
      static_assert(Q != qual::required,
                    "a required option cannot have a default");
      spec.flag_default = on;
      return *this;
    }

  private:
    void add(std::string_view s) {
      if (detail::starts_with_dash(s)) {
        const bool is_short = s.size() == 2 && s[1] != '-';
        const bool is_long = s.size() > 2 && s[1] == '-' && s[2] != '-' &&
                             s.find('=') == std::string_view::npos;
        if (!is_short && !is_long)
          throw std::invalid_argument(std::format(
              "hekate: bad option name '{}' (use -x or --long-name)", s));
        spec.names.emplace_back(s);
      } else {
        if (!spec.description.empty())
          throw std::invalid_argument(std::format(
              "hekate: opt has two descriptions: '{}' and '{}'",
              spec.description, s));
        spec.description = s;
      }
    }
  };

  /// A positional parameter: param<type::string, 1, unbounded>("files",
  /// "Files to process"). With one argument, it is the description and
  /// the name shown in usage is "arg".
  template <type T, int Min = 0, int Max = unbounded> class param {
    static_assert(T != type::flag, "a positional parameter cannot be a flag");
    static_assert(Min >= 0, "Min must be >= 0");
    static_assert(Max == unbounded || Max >= Min, "Max must be >= Min");
    static_assert(Max != 0, "a parameter that accepts nothing is useless");

  public:
    detail::param_spec spec;

    explicit param(std::string description)
        : param("arg", std::move(description)) {}
    param(std::string name, std::string description) {
      spec = {T, Min, Max, std::move(name), std::move(description)};
    }

    static constexpr type get_type() { return T; }
    static constexpr int get_min() { return Min; }
    static constexpr int get_max() { return Max; }
  };

  /// Description for a cmd: c << about("Walk somewhere").
  struct about {
    std::string text;
  };

  /// Shells that Hekate can generate completion scripts for.
  enum class shell { bash, fish, zsh };

  /// Adds a sub-command (default name "completions") that prints a
  /// completion script: app << completions(). Then, for example,
  ///   app completions fish | source
  struct completions {
    std::string name = "completions";
  };

  /// What to offer for the word being completed.
  struct completion_result {
    bool files = false; ///< let the shell complete file names
    /// Candidates and their descriptions (description may be empty).
    std::vector<std::pair<std::string, std::string>> items;
  };

  namespace detail {
    /// First argument that makes a cli answer a completion request.
    inline constexpr std::string_view complete_token = "__complete";

    inline std::optional<shell> parse_shell(std::string_view s) {
      if (s == "bash") return shell::bash;
      if (s == "fish") return shell::fish;
      if (s == "zsh") return shell::zsh;
      return std::nullopt;
    }

    /// Program name made safe for use in a shell function name.
    inline std::string ident(std::string_view prog) {
      std::string r;
      for (char ch : prog)
        r += std::isalnum(static_cast<unsigned char>(ch)) ? ch : '_';
      return r;
    }

    /// The scripts call `prog __complete <words...> <current word>`. The
    /// reply's first line is ":files" (complete file names) or ":words";
    /// each further line is a candidate, optionally followed by a tab and
    /// a description.
    inline std::string completion_script(shell sh, std::string_view prog) {
      const std::string f = ident(prog);
      switch (sh) {
      case shell::fish:
        return std::format(
            R"(# fish completion for {0}, generated by Hekate
function __{1}_complete
    set -l tokens (commandline -xpc 2>/dev/null; or commandline -opc)
    set -e tokens[1]
    set -l cur (commandline -ct)
    set -l out (command {0} {2} $tokens "$cur" 2>/dev/null)
    if test "$out[1]" = :files
        __fish_complete_path "$cur"
    else if set -q out[1]
        set -e out[1]
        printf '%s\n' $out
    end
end
complete -c {0} -f -a '(__{1}_complete)'
)",
            prog, f, complete_token);
      case shell::bash:
        return std::format(
            R"(# bash completion for {0}, generated by Hekate
_{1}_complete() {{
    local line=${{COMP_LINE:0:COMP_POINT}}
    local -a words
    read -ra words <<< "$line"
    [[ $line == *[[:space:]] ]] && words+=("")
    local cur=${{words[-1]}}
    local IFS=$'\n'
    local -a out=($(command {0} {2} "${{words[@]:1}}" 2>/dev/null))
    COMPREPLY=()
    if [[ ${{out[0]}} == :files ]]; then
        COMPREPLY=($(compgen -f -- "$cur"))
    else
        local l
        for l in "${{out[@]:1}}"; do COMPREPLY+=("${{l%%$'\t'*}}"); done
    fi
}}
complete -o filenames -F _{1}_complete {0}
)",
            prog, f, complete_token);
      case shell::zsh:
        return std::format(
            R"(#compdef {0}
# zsh completion for {0}, generated by Hekate
_{1}() {{
    local -a out cands
    local l
    out=("${{(@f)$(command {0} {2} "${{(@Q)words[2,CURRENT-1]}}" "${{(Q)words[CURRENT]}}" 2>/dev/null)}}")
    if [[ $out[1] == :files ]]; then
        _files
        return
    fi
    for l in "${{(@)out[2,-1]}}"; do
        [[ -z $l ]] && continue
        if [[ $l == *$'\t'* ]]; then
            cands+=("${{${{l%%$'\t'*}}//:/\\:}}:${{l#*$'\t'}}")
        else
            cands+=("${{l//:/\\:}}")
        fi
    done
    (( $#cands )) && _describe -t values '{0}' cands
}}
if [[ $funcstack[1] == _{1} ]]; then
    _{1} "$@"
else
    compdef _{1} {0}
fi
)",
            prog, f, complete_token);
      }
      return {};
    }

    /// Descriptions go on one line after a tab, so flatten them.
    inline std::string one_line(std::string s) {
      for (char &ch : s)
        if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
      return s;
    }
  } // namespace detail

  /**
   * A command. Commands nest to any depth; the tree is owned by the
   * root (normally a cli).
   */
  class cmd {
  public:
    using build_f = std::function<void(cmd &)>;
    using run_f = std::function<int(cmd &)>;

    explicit cmd(std::string name, build_f build = {}, run_f run = {})
        : m_name(std::move(name)), m_run(std::move(run)) {
      if (detail::starts_with_dash(m_name))
        throw std::invalid_argument(std::format(
            "hekate: command name '{}' must not start with '-'", m_name));
      if (build) build(*this);
    }

    /// Accepts void-returning run callbacks too.
    template <detail::void_callback F>
    cmd(std::string name, build_f build, F &&run)
        : cmd(std::move(name), std::move(build), wrap(std::forward<F>(run))) {
    }

    cmd(const cmd &) = delete;
    cmd &operator=(const cmd &) = delete;
    cmd(cmd &&other) noexcept { steal(std::move(other)); }
    cmd &operator=(cmd &&other) noexcept {
      if (this != &other) steal(std::move(other));
      return *this;
    }
    virtual ~cmd() = default;

    // ---------------------------------------------------------------- DSL

    template <type T, qual Q> cmd &operator<<(opt<T, Q> o) {
      for (const auto &n : o.spec.names)
        if (find_local_option(n))
          throw std::logic_error(std::format(
              "hekate: option '{}' defined twice in '{}'", n, m_name));
      m_opts.push_back(std::move(o.spec));
      m_results.emplace_back();
      return *this;
    }

    template <type T, int Min, int Max> cmd &operator<<(param<T, Min, Max> p) {
      m_params.push_back(std::move(p.spec));
      return *this;
    }

    cmd &operator<<(cmd &&sub) {
      if (find_sub(sub.m_name))
        throw std::logic_error(std::format(
            "hekate: sub-command '{}' defined twice in '{}'", sub.m_name,
            m_name));
      auto &child = m_subs.emplace_back(std::make_unique<cmd>(std::move(sub)));
      child->m_parent = this;
      return *this;
    }

    cmd &operator<<(about a) {
      m_about = std::move(a.text);
      return *this;
    }

    /// Adds the "completions <shell>" sub-command; see `completions`.
    cmd &operator<<(completions c) {
      cmd sub(
          std::move(c.name),
          [](cmd &s) {
            s << about("Print a shell completion script")
              << param<type::string, 1, 1>("shell", "bash, fish or zsh");
          },
          [](cmd &s) -> int {
            const std::string &name = s.params(0)[0];
            auto sh = detail::parse_shell(name);
            if (!sh) {
              std::cerr << std::format(
                  "{}: error: unknown shell '{}' (use bash, fish or zsh)\n",
                  s.path(), name);
              return 2;
            }
            std::cout << s.root().completion_script(*sh);
            return 0;
          });
      sub.m_completer = true;
      return *this << std::move(sub);
    }

    /// Run callback; may return void or an exit code.
    template <typename F>
      requires detail::void_callback<F> || detail::int_callback<F>
    cmd &operator<<(F &&run) {
      m_run = wrap(std::forward<F>(run));
      return *this;
    }

    // -------------------------------------------------------------- query
    // Valid after parsing, e.g. inside a run callback. Option lookups
    // search this command first and then its ancestors, so a leaf
    // callback can read global options. Names may be given as "-a",
    // "--all" or "all".

    const std::string &name() const noexcept { return m_name; }
    const std::string &description() const noexcept { return m_about; }
    cmd *parent() const noexcept { return m_parent; }
    /// Did this command appear on the command line?
    bool invoked() const noexcept { return m_invoked; }
    /// The sub-command chosen below this one, if any.
    const cmd *selected() const noexcept { return m_selected; }

    /// "app fly through"
    std::string path() const {
      return m_parent ? std::format("{} {}", m_parent->path(), m_name)
                      : m_name;
    }

    /// Was the option given at all on the command line (including
    /// --no-xxx)? Defaults do not count.
    bool has(std::string_view option) const {
      return result(option).count > 0;
    }

    /// Flag state: given and not negated by --no-xxx. When not given,
    /// the flag's default (false unless declared otherwise).
    bool flag(std::string_view option) const {
      const auto &r = result(option);
      if (r.count == 0) return spec(option).flag_default;
      return !r.negated;
    }

    /// How many times the option was given (-vvv -> 3). Defaults do not
    /// count.
    std::size_t count(std::string_view option) const {
      return result(option).count;
    }

    /// Every value given for a repeatable option, in order; the default
    /// alone if none was given.
    std::span<const std::string> values(std::string_view option) const {
      const auto &v = result(option).values;
      const auto &s = spec(option);
      if (v.empty() && s.fallback) return std::span(&*s.fallback, 1);
      return v;
    }

    /// Last value given, else the default, if any.
    std::optional<std::string> value(std::string_view option) const {
      const auto &v = result(option).values;
      if (v.empty()) return spec(option).fallback;
      return v.back();
    }

    std::optional<double> number(std::string_view option) const {
      auto v = value(option);
      if (!v) return std::nullopt;
      return detail::to_number(*v).value(); // validated during parse
    }

    std::optional<unitary_value> unitary(std::string_view option) const {
      auto v = value(option);
      if (!v) return std::nullopt;
      return detail::to_unitary(*v).value();
    }

    /// All positional arguments of this command.
    std::span<const std::string> args() const noexcept {
      return m_positionals;
    }

    /// Positional arguments assigned to the param declared at `slot`
    /// (0-based, in declaration order).
    std::span<const std::string> params(std::size_t slot) const {
      if (slot >= m_slots.size())
        throw std::out_of_range(std::format(
            "hekate: '{}' has no param slot {}", m_name, slot));
      auto [off, len] = m_slots[slot];
      return std::span(m_positionals).subspan(off, len);
    }

    /// Direct child by name, or nullptr.
    cmd *find_sub(std::string_view name) const {
      auto it = std::ranges::find_if(
          m_subs, [&](const auto &s) { return s->m_name == name; });
      return it == m_subs.end() ? nullptr : it->get();
    }

    /// The top of the command tree.
    const cmd &root() const noexcept {
      const cmd *r = this;
      while (r->m_parent) r = r->m_parent;
      return *r;
    }

    // --------------------------------------------------------- completion

    /// Completion script for this program (named after the root).
    std::string completion_script(shell sh) const {
      return detail::completion_script(sh, root().m_name);
    }

    /// Candidates for the last of `words` (the word being typed, possibly
    /// empty); the words before it are the ones already on the command
    /// line after the program name. Nothing is parsed or stored.
    completion_result complete(std::span<const std::string> words) const {
      completion_result res;
      const std::string cur = words.empty() ? std::string{} : words.back();
      if (!words.empty()) words = words.first(words.size() - 1);

      // Walk the words already typed to find the current command.
      const cmd *c = this;
      const detail::option_spec *pending = nullptr; // awaiting a value
      bool only_positional = false;
      std::size_t positionals = 0;
      for (const auto &tok : words) {
        if (pending) {
          pending = nullptr;
          continue;
        }
        if (!only_positional && tok == "--") {
          only_positional = true;
          continue;
        }
        if (!only_positional && tok.starts_with("--")) {
          const auto eq = tok.find('=');
          auto [o, k] = c->lookup(std::string_view(tok).substr(0, eq));
          if (o && o->m_opts[k].takes_value() && eq == std::string::npos)
            pending = &o->m_opts[k];
          continue;
        }
        if (!only_positional && tok.size() > 1 && tok[0] == '-' &&
            !detail::is_negative_number(tok)) {
          for (std::size_t j = 1; j < tok.size(); ++j) {
            auto [o, k] = c->lookup(std::string{'-', tok[j]});
            if (!o) break;
            if (o->m_opts[k].takes_value()) {
              if (j + 1 == tok.size()) pending = &o->m_opts[k];
              break;
            }
          }
          continue;
        }
        if (!only_positional)
          if (const cmd *s = c->find_sub(tok)) {
            c = s;
            positionals = 0;
            continue;
          }
        ++positionals;
      }

      auto add = [&](std::string word, const std::string &desc) {
        if (word.starts_with(cur))
          res.items.emplace_back(std::move(word), detail::one_line(desc));
      };

      // The value of an option: no fixed choices yet, so offer file names
      // for string options and nothing for numbers.
      if (pending) {
        res.files = pending->kind == type::string || pending->kind == type::base;
        return res;
      }

      // Option names, from this command and its ancestors.
      if (!only_positional && cur.starts_with('-')) {
        if (cur.find('=') != std::string::npos) return res;
        std::vector<std::string_view> seen;
        auto fresh = [&](std::string_view n) {
          if (std::ranges::find(seen, n) != seen.end()) return false;
          seen.push_back(n);
          return true;
        };
        for (const cmd *a = c; a; a = a->m_parent)
          for (const auto &o : a->m_opts) {
            for (const auto &n : o.names)
              if (fresh(n)) add(n, o.description);
            if (o.kind == type::flag && cur.starts_with("--no-"))
              for (const auto &n : o.names)
                if (n.starts_with("--"))
                  add(std::format("--no-{}", n.substr(2)),
                      std::format("Negate {}", n));
          }
        if (fresh("-h") && fresh("--help")) {
          add("-h", "Show this help");
          add("--help", "Show this help");
        }
        return res;
      }

      // The argument of the completions sub-command.
      if (c->m_completer && positionals == 0) {
        for (const char *s : {"bash", "fish", "zsh"}) add(s, "");
        return res;
      }

      if (!only_positional)
        for (const auto &s : c->m_subs) add(s->m_name, s->m_about);

      if (res.items.empty()) {
        bool endless = false, takes_files = false;
        std::size_t room = 0;
        for (const auto &p : c->m_params) {
          if (p.max == unbounded) endless = true;
          else room += static_cast<std::size_t>(p.max);
          takes_files |= p.kind == type::string || p.kind == type::base;
        }
        res.files = takes_files && (endless || positionals < room);
      }
      return res;
    }

    // --------------------------------------------------------------- help

    std::string usage() const {
      std::string u = std::format("Usage: {}", path());
      if (!m_opts.empty() || !help_shadowed()) u += " [options]";
      for (const auto &p : m_params) u += " " + p.usage();
      if (!m_subs.empty())
        u += (m_run || !m_params.empty()) ? " [<command> ...]"
                                          : " <command> ...";
      return u;
    }

    void print_help(std::ostream &os) const {
      os << usage() << "\n";
      if (!m_about.empty()) os << "\n" << m_about << "\n";

      std::vector<std::pair<std::string, std::string>> rows;
      auto section = [&](std::string_view title) {
        if (rows.empty()) return;
        std::size_t w = 0;
        for (const auto &[l, r] : rows) w = std::max(w, l.size());
        os << "\n" << title << ":\n";
        for (const auto &[l, r] : rows)
          os << std::format("  {:<{}}  {}\n", l, w, r);
        rows.clear();
      };

      for (const auto &p : m_params) {
        std::string range =
            p.max == unbounded ? std::format("{}+", p.min)
            : p.min == p.max   ? std::format("{}", p.min)
                               : std::format("{}-{}", p.min, p.max);
        rows.emplace_back(std::format("<{}>", p.name),
                          std::format("{} ({})", p.description, range));
      }
      section("Arguments");

      for (const auto &o : m_opts) {
        std::string l;
        for (const auto &n : o.names) l += (l.empty() ? "" : ", ") + n;
        if (o.takes_value())
          l += std::format(" {}", detail::placeholder(o.kind));
        std::string r = o.description;
        if (o.kind == type::flag && o.display_name().starts_with("--"))
          r += std::format(" (negate with --no-{})",
                           detail::strip_dashes(o.display_name()));
        if (o.q == qual::required) r += " [required]";
        if (o.fallback) r += std::format(" (default: {})", *o.fallback);
        if (o.flag_default) r += " (default: on)";
        rows.emplace_back(std::move(l), std::move(r));
      }
      if (!help_shadowed()) rows.emplace_back("-h, --help", "Show this help");
      section("Options");

      for (const auto &s : m_subs) rows.emplace_back(s->m_name, s->m_about);
      section("Commands");
    }

    friend std::ostream &operator<<(std::ostream &os, const cmd &c) {
      c.print_help(os);
      return os;
    }

  protected:
    /// Parses args starting at index i. Descends into a sub-command when
    /// one is named; everything after it belongs to that sub-command
    /// (options of ancestors are still accepted there).
    void parse_from(std::span<const std::string> args, std::size_t i) {
      m_invoked = true;
      bool only_positional = false;

      while (i < args.size()) {
        const std::string &tok = args[i];

        if (!only_positional && tok == "--") {
          only_positional = true;
          ++i;
          continue;
        }

        if (!only_positional && tok.starts_with("--")) {
          i = parse_long(args, i);
          continue;
        }

        if (!only_positional && tok.size() > 1 && tok[0] == '-' &&
            !(detail::is_negative_number(tok) &&
              !lookup(std::string{'-', tok[1]}).first)) {
          i = parse_short(args, i);
          continue;
        }

        if (!only_positional) {
          if (cmd *sub = find_sub(tok)) {
            m_selected = sub;
            sub->parse_from(args, i + 1);
            return;
          }
        }

        m_positionals.push_back(tok);
        ++i;
      }
    }

    /// Checks required options and assigns positionals to params, for
    /// this command and every selected descendant.
    void validate() {
      // "completions" stands alone: its ancestors' required options
      // need not be given.
      for (std::size_t k = 0; k < m_opts.size() && !leaf().m_completer; ++k)
        if (m_opts[k].q == qual::required && m_results[k].count == 0)
          fail(std::format("missing required option '{}'",
                           m_opts[k].display_name()));

      assign_params();

      if (!m_selected && !m_subs.empty() && !m_run && m_params.empty())
        fail("expected a sub-command");

      if (m_selected) m_selected->validate();
    }

    /// Runs callbacks from the root down the selected path. Stops at the
    /// first non-zero exit code and returns it.
    int run_callbacks() {
      // "completions" stands alone: no ancestor callbacks.
      if (cmd &l = leaf(); l.m_completer) return l.m_run(l);
      if (m_run)
        if (int rc = m_run(*this); rc != 0) return rc;
      return m_selected ? m_selected->run_callbacks() : 0;
    }

    void reset() {
      m_invoked = false;
      m_selected = nullptr;
      m_positionals.clear();
      m_slots.clear();
      for (auto &r : m_results) r = {};
      for (auto &s : m_subs) s->reset();
    }

    void rename(std::string n) { m_name = std::move(n); }

    [[noreturn]] void fail(const std::string &msg) const {
      throw parse_error(msg, path());
    }

  private:
    std::string m_name;
    std::string m_about;
    cmd *m_parent = nullptr;
    std::vector<detail::option_spec> m_opts;
    std::vector<detail::param_spec> m_params;
    std::vector<std::unique_ptr<cmd>> m_subs;
    run_f m_run;

    // parse results (cleared by reset())
    std::vector<detail::opt_result> m_results; // parallel to m_opts
    std::vector<std::string> m_positionals;
    std::vector<std::pair<std::size_t, std::size_t>> m_slots;
    cmd *m_selected = nullptr;
    bool m_invoked = false;
    const cmd *m_help = nullptr; // only meaningful on the root
    bool m_completer = false;    // this is the "completions" sub-command

    template <typename F> static run_f wrap(F &&f) {
      if constexpr (detail::void_callback<F>)
        return [f = std::forward<F>(f)](cmd &c) mutable {
          std::invoke(f, c);
          return 0;
        };
      else
        return [f = std::forward<F>(f)](cmd &c) mutable {
          return static_cast<int>(std::invoke(f, c));
        };
    }

    void steal(cmd &&o) noexcept {
      m_name = std::move(o.m_name);
      m_about = std::move(o.m_about);
      m_parent = o.m_parent;
      m_opts = std::move(o.m_opts);
      m_params = std::move(o.m_params);
      m_subs = std::move(o.m_subs);
      m_run = std::move(o.m_run);
      m_results = std::move(o.m_results);
      m_positionals = std::move(o.m_positionals);
      m_slots = std::move(o.m_slots);
      m_selected = o.m_selected;
      m_invoked = o.m_invoked;
      m_help = o.m_help;
      m_completer = o.m_completer;
      // children must point at the new owner, not the moved-from object
      for (auto &s : m_subs) s->m_parent = this;
    }

    std::optional<std::size_t> find_local_option(std::string_view n) const {
      for (std::size_t k = 0; k < m_opts.size(); ++k)
        if (m_opts[k].matches(n)) return k;
      return std::nullopt;
    }

    /// Finds an option here or in an ancestor.
    std::pair<cmd *, std::size_t> lookup(std::string_view n) {
      for (cmd *c = this; c; c = c->m_parent)
        if (auto k = c->find_local_option(n)) return {c, *k};
      return {nullptr, 0};
    }

    std::pair<const cmd *, std::size_t> lookup(std::string_view n) const {
      for (const cmd *c = this; c; c = c->m_parent)
        if (auto k = c->find_local_option(n)) return {c, *k};
      return {nullptr, 0};
    }

    const detail::opt_result &result(std::string_view n) const {
      auto [owner, k] = lookup(n);
      if (!owner)
        throw std::invalid_argument(std::format(
            "hekate: no option '{}' visible from '{}'", n, path()));
      return owner->m_results[k];
    }

    const detail::option_spec &spec(std::string_view n) const {
      auto [owner, k] = lookup(n); // result() has already checked it exists
      return owner->m_opts[k];
    }

    /// The deepest selected command (this one if none is selected).
    cmd &leaf() {
      cmd *l = this;
      while (l->m_selected) l = l->m_selected;
      return *l;
    }
    const cmd &leaf() const { return const_cast<cmd *>(this)->leaf(); }

    bool has_completer() const {
      return m_completer ||
             std::ranges::any_of(m_subs, [](const auto &s) {
               return s->has_completer();
             });
    }

    bool help_shadowed() const {
      return find_local_option("-h") || find_local_option("--help");
    }

    void request_help() {
      cmd *root = this;
      while (root->m_parent) root = root->m_parent;
      root->m_help = this;
    }

    void record(cmd *owner, std::size_t k, std::optional<std::string> value,
                bool negated = false) {
      const auto &spec = owner->m_opts[k];
      auto &r = owner->m_results[k];
      if (value) {
        if (auto ok = detail::check(spec.kind, *value); !ok)
          fail(std::format("option '{}': {}", spec.display_name(),
                           ok.error()));
        r.values.push_back(std::move(*value));
      }
      ++r.count;
      r.negated = negated;
    }

    std::size_t parse_long(std::span<const std::string> args, std::size_t i) {
      std::string_view tok = args[i];
      std::string_view name = tok;
      std::optional<std::string> inline_value;
      if (auto eq = tok.find('='); eq != std::string_view::npos) {
        name = tok.substr(0, eq);
        inline_value = std::string(tok.substr(eq + 1));
      }

      auto [owner, k] = lookup(name);
      bool negated = false;
      if (!owner && name.starts_with("--no-")) {
        auto positive = std::format("--{}", name.substr(5));
        auto [o2, k2] = lookup(positive);
        if (o2 && o2->m_opts[k2].kind == type::flag) {
          owner = o2;
          k = k2;
          negated = true;
        }
      }

      if (!owner) {
        if ((name == "--help") && !help_shadowed()) {
          request_help();
          return args.size(); // stop parsing
        }
        fail(std::format("unknown option '{}'", name));
      }

      const auto &spec = owner->m_opts[k];
      if (!spec.takes_value()) {
        if (inline_value)
          fail(std::format("option '{}' does not take a value", name));
        record(owner, k, std::nullopt, negated);
        return i + 1;
      }
      if (inline_value) {
        record(owner, k, std::move(inline_value));
        return i + 1;
      }
      if (i + 1 >= args.size())
        fail(std::format("option '{}' needs a value", name));
      record(owner, k, args[i + 1]);
      return i + 2;
    }

    /// -abc (grouped flags), -n2, -n=2, -n 2
    std::size_t parse_short(std::span<const std::string> args,
                            std::size_t i) {
      std::string_view tok = args[i];
      for (std::size_t j = 1; j < tok.size(); ++j) {
        std::string name{'-', tok[j]};
        auto [owner, k] = lookup(name);
        if (!owner) {
          if (name == "-h" && !help_shadowed()) {
            request_help();
            return args.size();
          }
          fail(j == 1 ? std::format("unknown option '{}'", name)
                      : std::format("unknown option '{}' in '{}'", name, tok));
        }
        if (!owner->m_opts[k].takes_value()) {
          record(owner, k, std::nullopt);
          continue;
        }
        std::string_view rest = tok.substr(j + 1);
        if (rest.starts_with('=')) rest.remove_prefix(1);
        if (!rest.empty()) {
          record(owner, k, std::string(rest));
          return i + 1;
        }
        if (i + 1 >= args.size())
          fail(std::format("option '{}' needs a value", name));
        record(owner, k, args[i + 1]);
        return i + 2;
      }
      return i + 1;
    }

    /// Distributes positionals over params left to right: each param
    /// takes as many as it may while leaving enough for the minimums of
    /// the params after it.
    void assign_params() {
      const std::size_t n = m_positionals.size();
      std::size_t used = 0;
      m_slots.clear();
      for (std::size_t k = 0; k < m_params.size(); ++k) {
        const auto &p = m_params[k];
        std::size_t later_min = 0;
        for (std::size_t m = k + 1; m < m_params.size(); ++m)
          later_min += static_cast<std::size_t>(m_params[m].min);
        const std::size_t avail =
            n - used > later_min ? n - used - later_min : 0;
        if (avail < static_cast<std::size_t>(p.min))
          fail(p.min == 1
                   ? std::format("missing argument <{}>", p.name)
                   : std::format("<{}> needs at least {} values, got {}",
                                 p.name, p.min, avail));
        const std::size_t take =
            p.max == unbounded
                ? avail
                : std::min(avail, static_cast<std::size_t>(p.max));
        for (std::size_t m = used; m < used + take; ++m)
          if (auto ok = detail::check(p.kind, m_positionals[m]); !ok)
            fail(std::format("argument <{}>: {}", p.name, ok.error()));
        m_slots.emplace_back(used, take);
        used += take;
      }
      if (used < n) fail(std::format("unexpected argument '{}'",
                                     m_positionals[used]));
    }

    friend class cli;
  };

  /**
   * The root command.
   */
  class cli : public cmd {
  public:
    explicit cli(std::string name = "", build_f build = {}, run_f run = {})
        : cmd(std::move(name), std::move(build), std::move(run)) {}

    template <detail::void_callback F>
    cli(std::string name, build_f build, F &&run)
        : cmd(std::move(name), std::move(build), std::forward<F>(run)) {}

    explicit cli(cmd &&c) : cmd(std::move(c)) {}

    /// Parse without running callbacks. Throws parse_error on bad input.
    /// Returns the command whose help was requested (-h/--help), or
    /// nullptr for a normal parse.
    const cmd *parse(std::span<const std::string> args) {
      reset();
      m_help = nullptr;
      parse_from(args, 0);
      if (m_help) return m_help;
      validate();
      return nullptr;
    }

    /// Parse, then run callbacks root -> leaf. Errors go to `err` and
    /// return 2; help goes to `out` and returns 0.
    int operator()(std::span<const std::string> args,
                   bool do_callbacks = true, std::ostream &out = std::cout,
                   std::ostream &err = std::cerr) {
      if (!args.empty() && args[0] == detail::complete_token &&
          has_completer()) {
        auto r = complete(args.subspan(1));
        out << (r.files ? ":files\n" : ":words\n");
        for (const auto &[word, desc] : r.items)
          out << word << (desc.empty() ? "" : "\t") << desc << '\n';
        return 0;
      }
      try {
        if (const cmd *h = parse(args)) {
          h->print_help(out);
          return 0;
        }
      } catch (const parse_error &e) {
        err << std::format("{}: error: {}\n", e.command_path(), e.what())
            << std::format("Try '{} --help' for more information.\n",
                           e.command_path());
        return 2;
      }
      return do_callbacks ? run_callbacks() : 0;
    }

    int operator()(const main_args_t &args, bool do_callbacks = true) {
      return (*this)(std::span<const std::string>(args), do_callbacks);
    }

    /// Straight from main(). Uses argv[0]'s basename as the program name
    /// if none was given.
    int operator()(int argc, const char *const *argv) {
      if (argc < 0 || (argc > 0 && !argv)) argc = 0;
      if (name().empty() && argc > 0 && argv[0]) {
        std::string_view p = argv[0];
        if (auto s = p.find_last_of("/\\"); s != std::string_view::npos)
          p.remove_prefix(s + 1);
        rename(std::string(p));
      }
      main_args_t args;
      for (int i = 1; i < argc; ++i)
        if (argv[i]) args.emplace_back(argv[i]);
      return (*this)(args);
    }

  };

} // namespace hekate
