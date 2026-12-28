# flatpak-builder creates _flatpak_build itself. Seed the client target
# there before Ninja starts, without touching the parallel test targets.
file(ARCHIVE_EXTRACT INPUT /app/rust-deps/target.tar
     DESTINATION "${CMAKE_CURRENT_LIST_DIR}/../engine/_flatpak_build")
