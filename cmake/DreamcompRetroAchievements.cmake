# Casual-mode RetroAchievements support via RecompAchievements (elripalda/RecompAchievements) and
# rcheevos (MIT). Pinned at a verified commit; fetched at configure time when
# DREAMCOMP_RETROACHIEVEMENTS is ON. Licences: THIRD_PARTY_NOTICES.md.
#
# Defines:
#   rl_achievements  static library (casual-only RetroAchievements client + rcheevos + cJSON)

include(FetchContent)

if(MSVC OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  set(DREAMCOMP_RA_NO_WARNINGS /w)
else()
  set(DREAMCOMP_RA_NO_WARNINGS -w)
endif()

set(DREAMCOMP_RA_COMMIT 493eca89f4951a6055008bcdba83e00ed39aeae5)

function(_dreamcomp_fetch_ra)
  set(BUILD_SHARED_LIBS OFF)
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(CMAKE_COMPILE_WARNING_AS_ERROR OFF)
  set(RL_ACH_RETROACHIEVEMENTS ON)
  set(RL_ACH_TESTS OFF)
  set(RL_ACH_SAMPLES OFF)
  FetchContent_Declare(dreamcomp_ra
    URL https://github.com/elripalda/RecompAchievements/archive/${DREAMCOMP_RA_COMMIT}.tar.gz
    SOURCE_SUBDIR sdk
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
  FetchContent_MakeAvailable(dreamcomp_ra)
  if(TARGET rl_achievements)
    target_compile_options(rl_achievements PRIVATE ${DREAMCOMP_RA_NO_WARNINGS})
  endif()
endfunction()
_dreamcomp_fetch_ra()
