#include "terminal.hpp"
#include "editor.hpp"
#include <cstdio>
#include <clocale>

int main(int argc, char** argv) {
    std::setlocale(LC_ALL, ""); // needed for correct wcwidth() behavior on UTF-8 locales

    Terminal term;
    if (!term.init()) {
        std::fprintf(stderr, "termedit: stdin/stdout must be a terminal.\n");
        return 1;
    }

    Editor editor(term);
    if (argc > 1) {
        if (!editor.openFile(argv[1])) {
            term.shutdown();
            return 1;
        }
    }
    editor.run();
    term.shutdown();
    return 0;
}
