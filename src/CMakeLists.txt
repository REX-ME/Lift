rcmConfigureObject(liftObj
    ALIAS lift::obj
    SOURCES liftCommon.c
        $<$<PLATFORM_ID:Windows>:liftWin32.c>
        $<$<NOT:$<PLATFORM_ID:Windows>>:liftPosix.c>
    PROFILE liftProf
    INCLUDE "${PROJECT_SOURCE_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}"
    DEFINE _RCM_SHARED_
    LIFT_EXPORTS
)

rcmAddLibrary(liftLib
    SHARED
    DEFINE_LINKAGE
    ALIAS lift::lib
    SOURCES $<TARGET_OBJECTS:liftObj>
    PUBLIC_INCLUDE "${PROJECT_SOURCE_DIR}/include"
    LINK
        $<$<PLATFORM_ID:Windows>:shell32 advapi32 bcrypt>
        $<$<NOT:$<PLATFORM_ID:Windows>>:pam>
)

set_target_properties(liftLib PROPERTIES OUTPUT_NAME "lift")

rcmAddExecutable(lift
    SOURCES main.c
    PROFILE liftProf
    INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}"
    LINK lift::lib
)

rcmGenerateBuildInfo(
    TARGETS liftLib lift
    PREFIX LIFT_
)

install(TARGETS liftLib lift
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/" DESTINATION include/lift)
