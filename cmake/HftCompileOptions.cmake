# Compile settings for our own targets. Applied per target (not globally) so
# third-party code such as GoogleTest builds with its own flags.
function(hft_target_defaults target)
  target_compile_options(${target} PRIVATE
    -Wall -Wextra -Wpedantic
    -Wconversion -Wsign-conversion -Wshadow -Wold-style-cast
    -Wnon-virtual-dtor -Woverloaded-virtual -Wcast-align
    -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough)
  if(HFT_WARNINGS_AS_ERRORS)
    target_compile_options(${target} PRIVATE -Werror)
  endif()
endfunction()

# Sanitizers apply to everything we compile, dependencies included
if(HFT_SANITIZE)
  if(HFT_SANITIZE MATCHES "thread" AND HFT_SANITIZE MATCHES "address")
    message(FATAL_ERROR "ThreadSanitizer cannot be combined with AddressSanitizer")
  endif()
  string(REPLACE ";" "," _hft_sanitizers "${HFT_SANITIZE}")
  add_compile_options(-fsanitize=${_hft_sanitizers} -fno-omit-frame-pointer
                      -fno-sanitize-recover=all)
  add_link_options(-fsanitize=${_hft_sanitizers})
endif()
