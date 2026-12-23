cmake_minimum_required(VERSION 3.16)

# The game sources are compiled through Python's preproc_launcher.py. With
# ccache enabled, long compile command lines on Windows are passed to that
# launcher via an @response file, which Python cannot execute as a script.
# Keep ccache out of this project's build so clean builds stay reliable.
set(CCACHE_ENABLE OFF CACHE BOOL "Disable ccache for the custom preprocessor launcher" FORCE)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(pokeemerald_francis)

fatfs_create_spiflash_image(storage "${CMAKE_CURRENT_LIST_DIR}/assets" FLASH_IN_PROJECT)
