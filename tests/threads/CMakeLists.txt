FIND_PACKAGE(Threads REQUIRED)

ADD_EXECUTABLE(signal-stress signal_stress.c)
TARGET_LINK_LIBRARIES(signal-stress libucode Threads::Threads)

ADD_TEST(NAME signal-stress COMMAND $<TARGET_FILE:signal-stress>)

ADD_EXECUTABLE(signal-fork signal_fork.c)
TARGET_LINK_LIBRARIES(signal-fork libucode Threads::Threads)

ADD_TEST(NAME signal-fork COMMAND $<TARGET_FILE:signal-fork>)

ADD_EXECUTABLE(signal-forward signal_forward.c)
TARGET_LINK_LIBRARIES(signal-forward libucode Threads::Threads)

ADD_TEST(NAME signal-forward COMMAND $<TARGET_FILE:signal-forward>)
