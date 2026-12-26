# SPDX-License-Identifier: Apache-2.0
# Fails when a source calls getenv() other than through secure_env().
#
# Default (resolver sources): none is allowed; they read through secure_env
# (src/utils/secure_env.hpp).
#
# -DSTRICT=ON (every other library source): no getenv of any kind, secure or
# not, since configuration is read by the resolver only. A line marked
# BLASIUS_ALLOW_GETENV is the exception, as in secure_env itself; each needs a reason on that line.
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
