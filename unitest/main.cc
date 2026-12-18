#include "co/unitest.h"

int main(int argc, char** argv) {
    flag::parse(argc, argv);
    return co::run_unitests() != 0;
}
