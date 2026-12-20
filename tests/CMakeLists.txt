rcmAddTest(liftTests
    SOURCES testLift.c
        $<TARGET_OBJECTS:liftObj>
    INCLUDE "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/src"
    DEFINE _RCM_SHARED_ LIFT_EXPORTS
    LINK
        $<$<PLATFORM_ID:Windows>:shell32 advapi32 bcrypt>
        $<$<NOT:$<PLATFORM_ID:Windows>>:pam>
)
