INCLUDE_DIRECTORIES(BEFORE ..)

SET(
        sources
        main.cpp
        TestContentBoxFinder.cpp
)
SOURCE_GROUP("Sources" FILES ${sources})

SET(
        libs
        fix_orientation page_split deskew select_content page_layout output stcore
        page_layout output
        dewarping zones interaction imageproc math foundation exporting
        ${Boost_UNIT_TEST_FRAMEWORK_LIBRARY} ${EXTRA_LIBS}
)

ADD_EXECUTABLE(select_content_tests ${sources})
TARGET_LINK_LIBRARIES(select_content_tests Qt${QT_VERSION_MAJOR}::Widgets Qt${QT_VERSION_MAJOR}::Xml)
TARGET_LINK_LIBRARIES(select_content_tests ${libs})

# We want the executable located where we copy all the DLLs.
SET_TARGET_PROPERTIES(
        select_content_tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
)

ADD_TEST(NAME select_content_tests COMMAND select_content_tests --log_level=message)
