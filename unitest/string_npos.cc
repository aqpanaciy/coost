#include "co/string.h"

namespace test {

// The address of the inline constant must be shared across translation units.
const size_t* npos_address_from_other_tu() {
    return &co::string::npos;
}

} // test
