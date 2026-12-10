#include <kiln/core/build_info.hpp>
#include <kiln/core/log.hpp>

int main()
{
    kiln::log::info("Taw {}", TAW_VERSION);
    kiln::log_build_info();
    return 0;
}
