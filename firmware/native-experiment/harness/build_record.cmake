# The build record of a native binary: <binary>.sources, rewritten after every link
# of the binary. It names the binary's SHA-256 and the SHA-256 of every source file
# it was built from. Runners check it before they use the binary (stage-c/build_record.py).
#
# The record exists because make and ninja go by modification times. A source put back
# with an older time (mv of a saved copy, cp -p, tar -x) doesn't trigger a rebuild,
# so the binary built from the changed file stays. Its record still names the changed
# file's hash, so a runner refuses it.
#
# Every file in the record is also a link dependency of the binary (LINK_DEPENDS).
# Editing any of them with a new time relinks the binary and rewrites its record, so a
# normal edit and rebuild always leaves a record that matches.
#
# A relink doesn't mean every changed file was compiled again, and a build need not link
# a recorded binary at all: one target alone, a library, a build that fails or is stopped
# all compile files into objects that a later build links. So the record says what each
# file was when it was compiled, and the folder's state (tandem-build-state/) carries that
# from build to build: one entry per recorded file, its hash and a time. Every build of the
# folder, whatever its target, first runs the stamp (tandem-build-stamp: every library and
# executable of the folder depends on it), which takes each file into the state:
#   - unchanged since its entry: kept, timed now;
#   - changed, and newer (in whole seconds, as make compares) than its entry and than every
#     object the folder holds: taken, as make will compile it before anything links it;
#   - changed without that (put back with an older time, or given a time from a build
#     already run): make may never compile it, or compiled it before it was put back, so
#     what the objects hold is not known.
# After each link the record names each file as the state has it; one changed since this
# build's stamp (while the build ran, before or after its compile) is not known either. A
# file not known is named in the record by a hash no file has (build_record.UNKNOWN), so
# the runner refuses the binary, and stays so until the file is touched (the next build
# compiles it and takes it) or the build is cleaned. Cleaning removes the records and the
# state (ADDITIONAL_CLEAN_FILES); a folder with no state takes every file as it is.
#
# Not covered: what a record doesn't name. The native project's firmware binaries name
# platformio.ini, the M5 libraries' install metadata and M5Cardputer's sources, but not
# the other libraries' sources, so an edit inside an installed M5GFX that leaves its
# metadata as it was goes unseen. Nor the compiler and SDK headers, a file changed and
# changed back within one build, a build folder whose objects were stale before its
# first stamp, objects or state entries given older times by hand, and a build of the
# same folder from two processes at once.
#
# include()d: defines tandem_build_record(<target> DIRS <dir>... FILES <file>...
# [INSTALLED_UNDER <dir>]), and the stamp once the including project's top-level folder is
# done. A target defined in another folder gets its record from <target>-build-record, a
# target of this one. The record names a file under INSTALLED_UNDER (libraries a package
# manager installed) "installed", not "source": checked the same, but no checkout holds it
# when it lies outside the tree (build_record.differs_at).
# cmake -DINPUTS=<list file> -DSTATE=<dir> -DOBJECTS=<build folder> -P build_record.cmake:
# the stamp. cmake -DBINARY=<file> -DINPUTS=<list file> -DSTATE=<dir> [-DINSTALLED_UNDER=<dir>]
# -P build_record.cmake: writes the binary's record.

if(CMAKE_SCRIPT_MODE_FILE)
  if(NOT STATE)
    message(FATAL_ERROR "build record: STATE (the build folder's state directory) is not set")
  endif()
  # What a file is when what it held at its last compile isn't known: no SHA-256 is this.
  set(unknown "0000000000000000000000000000000000000000000000000000000000000000")
  file(STRINGS "${INPUTS}" inputs)
  set(not_known)
  set(judged)
  if(NOT DEFINED BINARY)
    # The stamp, before anything of the folder is compiled. The newest object: every
    # compile since the folder's last stamp came after it, so a file whose time isn't past
    # both may hold what it had then or not; make, which goes by the object, won't tell.
    file(GLOB_RECURSE objects LIST_DIRECTORIES false "${OBJECTS}/*.o")
    list(FILTER objects INCLUDE REGEX "/CMakeFiles/[^/]+\\.dir/")
    set(newest 0)
    foreach(o IN LISTS objects)
      file(TIMESTAMP "${o}" t "%s")
      if(t GREATER newest)
        set(newest ${t})
      endif()
    endforeach()
  endif()
  foreach(f IN LISTS inputs)
    file(SHA256 "${f}" h)
    file(TIMESTAMP "${f}" t "%s")
    string(SHA1 key "${f}")
    set(entry "")
    if(EXISTS "${STATE}/${key}")
      file(STRINGS "${STATE}/${key}" line LIMIT_COUNT 1)
      if(NOT line MATCHES "^([0-9a-f]+) ")
        message(FATAL_ERROR "build record: ${STATE}/${key} is not a state entry; clean the build")
      endif()
      set(entry "${CMAKE_MATCH_1}")
      file(TIMESTAMP "${STATE}/${key}" entry_time "%s")
    endif()
    if(NOT DEFINED BINARY)
      # Changed since the last stamp and newer (in whole seconds, as make compares) than it
      # and every object: make compiles it in this build or the next that needs it. Changed
      # without that: it may never be compiled, or it was compiled before it was put back.
      if(NOT entry STREQUAL "" AND NOT h STREQUAL entry
         AND NOT (t GREATER entry_time AND t GREATER newest))
        set(h "${unknown}")
      endif()
    elseif(NOT h STREQUAL entry)
      # The record, after the link: the file as this build's stamp took it. Changed since,
      # it was changed while the build ran, before or after it was compiled.
      set(h "${unknown}")
    endif()
    if(h STREQUAL unknown)
      list(APPEND not_known "${f}")
    endif()
    list(APPEND judged "${key} ${h}")
  endforeach()
  if(not_known)
    list(JOIN not_known "\n  " names)
    message(WARNING "build record: put back with an older time than the build's, or changed while it ran, so "
                    "what the build compiled from them is not known; binaries built with them are refused "
                    "until they are touched or the build is cleaned:\n  ${names}")
  endif()
  if(DEFINED BINARY)
    # Through a temporary name, so a record is whole or absent; a stale one names the old
    # binary's hash, which no longer matches.
    file(SHA256 "${BINARY}" binary_sha)
    set(text "tandem-build-record 1\nbinary ${binary_sha} ${BINARY}\n")
    foreach(f IN LISTS inputs)
      list(POP_FRONT judged pair)
      string(REPLACE " " ";" pair "${pair}")
      list(GET pair 1 h)
      set(kind source)
      if(INSTALLED_UNDER)
        string(FIND "${f}" "${INSTALLED_UNDER}/" at)
        if(at EQUAL 0)
          set(kind installed)
        endif()
      endif()
      string(APPEND text "${kind} ${h} ${f}\n")
    endforeach()
    file(WRITE "${BINARY}.sources.tmp" "${text}")
    file(RENAME "${BINARY}.sources.tmp" "${BINARY}.sources")
  else()
    file(MAKE_DIRECTORY "${STATE}")
    foreach(f IN LISTS inputs)
      list(POP_FRONT judged pair)
      string(REPLACE " " ";" pair "${pair}")
      list(GET pair 0 key)
      list(GET pair 1 h)
      file(WRITE "${STATE}/${key}.tmp" "${h} ${f}\n")
      file(RENAME "${STATE}/${key}.tmp" "${STATE}/${key}")
    endforeach()
  endif()
  return()
endif()

set(TANDEM_BUILD_RECORD_SCRIPT ${CMAKE_CURRENT_LIST_FILE})

function(tandem_build_record target)
  cmake_parse_arguments(R "" "INSTALLED_UNDER" "DIRS;FILES" ${ARGN})
  set(inputs)
  foreach(f IN LISTS R_FILES)
    cmake_path(ABSOLUTE_PATH f NORMALIZE)
    list(APPEND inputs ${f})
  endforeach()
  foreach(d IN LISTS R_DIRS)
    cmake_path(ABSOLUTE_PATH d NORMALIZE)
    string(REGEX REPLACE "/$" "" d "${d}")
    # CONFIGURE_DEPENDS: a file added or removed reconfigures before the next build.
    file(GLOB_RECURSE found CONFIGURE_DEPENDS LIST_DIRECTORIES false
         ${d}/*.c ${d}/*.cc ${d}/*.cpp ${d}/*.h ${d}/*.hpp ${d}/*.inc ${d}/*.ipp ${d}/CMakeLists.txt ${d}/*.cmake)
    list(APPEND inputs ${found})
  endforeach()
  list(REMOVE_DUPLICATES inputs)
  list(SORT inputs)
  set(list_file ${CMAKE_CURRENT_BINARY_DIR}/${target}.record-inputs)
  string(JOIN "\n" text ${inputs})
  file(WRITE ${list_file} "${text}\n")
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${inputs})
  set_property(GLOBAL APPEND PROPERTY TANDEM_BUILD_RECORD_INPUTS ${inputs})
  get_property(stamped GLOBAL PROPERTY TANDEM_BUILD_STAMP)
  if(NOT stamped)
    set_property(GLOBAL PROPERTY TANDEM_BUILD_STAMP TRUE)
    cmake_language(DEFER DIRECTORY ${CMAKE_SOURCE_DIR} CALL _tandem_build_stamp)
  endif()
  # A clean build starts the record and the folder's state afresh: they describe objects
  # now gone.
  set(state ${CMAKE_BINARY_DIR}/tandem-build-state)
  set_property(TARGET ${target} APPEND PROPERTY ADDITIONAL_CLEAN_FILES $<TARGET_FILE:${target}>.sources ${state})
  set(installed)
  if(R_INSTALLED_UNDER)
    cmake_path(ABSOLUTE_PATH R_INSTALLED_UNDER NORMALIZE)
    string(REGEX REPLACE "/$" "" R_INSTALLED_UNDER "${R_INSTALLED_UNDER}")
    set(installed -DINSTALLED_UNDER=${R_INSTALLED_UNDER})
  endif()
  set(write_record ${CMAKE_COMMAND} -DBINARY=$<TARGET_FILE:${target}> -DINPUTS=${list_file} -DSTATE=${state}
      ${installed} -P ${TANDEM_BUILD_RECORD_SCRIPT})
  get_target_property(defined_in ${target} SOURCE_DIR)
  if(defined_in STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_custom_command(TARGET ${target} POST_BUILD COMMAND ${write_record} VERBATIM)
  else()
    # A target another project's CMake defines (tandem-headless, from platform/headless):
    # CMake attaches a post-link step only in the folder that created the target. So a
    # target of this folder writes the record after every build of the folder, the binary
    # built first. A build of that one target alone leaves the old record, which names the
    # old binary: refused until the folder is built.
    add_custom_target(${target}-build-record ALL COMMAND ${write_record} VERBATIM)
    add_dependencies(${target}-build-record ${target})
  endif()
endfunction()

# The folder's stamp, set up once its top-level CMakeLists.txt is done and every record is
# declared: a target that every library and executable of the folder depends on, so it runs
# before anything is compiled, whatever is built (one target alone, a library, a build that
# then fails), and takes every recorded file into the folder's state.
function(_tandem_build_stamp)
  get_property(inputs GLOBAL PROPERTY TANDEM_BUILD_RECORD_INPUTS)
  list(REMOVE_DUPLICATES inputs)
  list(SORT inputs)
  set(list_file ${CMAKE_BINARY_DIR}/tandem-build-stamp.inputs)
  string(JOIN "\n" text ${inputs})
  file(WRITE ${list_file} "${text}\n")
  add_custom_target(tandem-build-stamp
    COMMAND ${CMAKE_COMMAND} -DINPUTS=${list_file} -DSTATE=${CMAKE_BINARY_DIR}/tandem-build-state
            -DOBJECTS=${CMAKE_BINARY_DIR} -P ${CMAKE_CURRENT_FUNCTION_LIST_FILE}
    VERBATIM)
  set(dirs ${CMAKE_SOURCE_DIR})
  while(dirs)
    list(POP_FRONT dirs d)
    get_property(targets DIRECTORY ${d} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(t IN LISTS targets)
      get_target_property(type ${t} TYPE)
      if(type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
        add_dependencies(${t} tandem-build-stamp)
      endif()
    endforeach()
    get_property(subdirs DIRECTORY ${d} PROPERTY SUBDIRECTORIES)
    list(APPEND dirs ${subdirs})
  endwhile()
endfunction()
