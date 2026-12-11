# Finds QScintilla2 for Qt 6 and exposes QScintilla2::Qt6.

find_path(QSCINTILLA2_INCLUDE_DIR
    NAMES Qsci/qsciscintilla.h
    PATHS
        /usr/include/x86_64-linux-gnu/qt6
        /usr/include/aarch64-linux-gnu/qt6
        /usr/include/qt6
        /usr/local/include/qt6
)

find_library(QSCINTILLA2_LIBRARY
    NAMES qscintilla2_qt6
    PATHS
        /usr/lib/x86_64-linux-gnu
        /usr/lib/aarch64-linux-gnu
        /usr/lib
        /usr/local/lib
)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(QScintilla2
    REQUIRED_VARS QSCINTILLA2_LIBRARY QSCINTILLA2_INCLUDE_DIR
)

if(QScintilla2_FOUND AND NOT TARGET QScintilla2::Qt6)
    add_library(QScintilla2::Qt6 UNKNOWN IMPORTED)
    set_target_properties(QScintilla2::Qt6 PROPERTIES
        IMPORTED_LOCATION "${QSCINTILLA2_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${QSCINTILLA2_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "Qt6::Widgets"
    )
endif()
