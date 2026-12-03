# The sanitizers in env:native_sanitized must be linked in as well as compiled in, and PlatformIO passes build_flags
# such as -fsanitize only to the compiler.
Import('env')
env.Append(LINKFLAGS=['-fsanitize=address,undefined'])
