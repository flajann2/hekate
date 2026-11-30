#include <hekate/hekate>

#include <iostream>

using namespace hekate;

int main(int argc, char **argv) {
  cli app;
  app << about("Echo the parameters back.")
      << param<type::string>("words", "Words to echo")
      << [](cmd &c) {
           for (const auto &w : c.params(0)) std::cout << w << '\n';
         };

  return app(argc, argv);
}
