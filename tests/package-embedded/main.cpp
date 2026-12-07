// Starts Sonde::Embedded, takes a mark, says "ready", and stops at the end of standard input.

#include <sonde/embedded.h>
#include <sonde/marks.h>

#include <cstdio>
#include <iostream>
#include <string>

int main()
{
    Sonde::EmbeddedServer sonde("package-embedded", "1.0");
    if (!sonde.start() || !sonde.isRunning()) {
        std::fprintf(stderr, "not started: %s\n", sonde.lastError().c_str());
        return 1;
    }
    Sonde::mark("package.mark", "1");
    std::printf("ready\n");
    std::fflush(stdout);
    std::string line;
    std::getline(std::cin, line);
    return 0;
}
