# Taw's own third-party dependencies; Kiln fetches the rest (kiln/cmake/KilnDependencies.cmake). Pinned to exact tags
# and declared SYSTEM so their headers don't trigger our warnings.

include(FetchContent)

# --- toml++: level files (game/levels/*.toml, HANDBOOK A-045) ------------------------
# Header-only; only the level loader includes it. Its tests, examples and install rules are off unless it is the
# top-level project.
FetchContent_Declare(tomlplusplus
    GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
    GIT_TAG        v3.5.1
    GIT_SHALLOW    TRUE
    SYSTEM)

FetchContent_MakeAvailable(tomlplusplus)
