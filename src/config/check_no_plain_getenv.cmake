# SPDX-License-Identifier: Apache-2.0
# Fails when a source calls getenv() other than through secure_env().
#
# Default (resolver sources): the one allowed use is the macOS and Windows
# branches of secure_env itself, marked with BLASIUS_ALLOW_GETENV on the same
# line.
#
# -DSTRICT=ON (every other library source): no getenv of any kind, secure or
# not, since configuration is read by the resolver only. A line marked
# BLASIUS_ALLOW_GETENV is the exception; each needs a reason on that line.
string(REPLACE "|" ";" SOURCES "${SOURCES}")
if(STRICT)
    set(pattern "getenv[ ]*\\(")
else()
    set(pattern "(^|[^_a-z])getenv[ ]*\\(")
endif()
foreach(src IN LISTS SOURCES)
    file(STRINGS "${src}" lines)
    set(n 0)
    foreach(line IN LISTS lines)
        math(EXPR n "${n} + 1")
        if(line MATCHES "${pattern}" AND NOT line MATCHES "BLASIUS_ALLOW_GETENV" AND NOT line MATCHES "^[ ]*(//|\\*)")
            message(SEND_ERROR "${src}:${n}: getenv() outside the resolver; read configuration through it: ${line}")
        endif()
    endforeach()
endforeach()
