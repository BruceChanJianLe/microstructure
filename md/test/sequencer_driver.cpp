#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "sequencer_canon.hpp"

int main() try {
  std::string line, name;
  std::size_t window = 8;
  std::vector<hft::md::test::Event> events;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string kind;
    in >> kind;
    if (kind == "case") {
      in >> name >> window;
      events.clear();
    } else if (kind == "P") {
      hft::md::test::Event e;
      e.kind = 'P';
      in >> e.t_us >> e.feed >> e.session >> e.seq >> e.count;
      events.push_back(e);
    } else if (kind == "T") {
      hft::md::test::Event e;
      e.kind = 'T';
      in >> e.t_us;
      events.push_back(e);
    } else if (kind == "end") {
      for (const auto &l : hft::md::test::run_case(name, window, events)) {
        std::cout << l << '\n';
      }
    }
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << "sequencer_driver: " << e.what() << '\n';
  return -1;
}
