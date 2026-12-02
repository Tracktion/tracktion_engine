/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

#if TRACKTION_UNIT_TESTS && defined (__linux__)

#include "../../3rd_party/doctest/tracktion_doctest.hpp"

namespace tracktion::inline graph {

TEST_SUITE ("tracktion_graph")
{
    TEST_CASE ("Real-time thread priority within RLIMIT_RTPRIO")
    {
        // An unprivileged process can only use real-time priorities up to its
        // soft RLIMIT_RTPRIO, so lower that below the 99 the pool asks for.
        // Lowering a soft limit is always allowed.
        rlimit original {};
        REQUIRE (getrlimit (RLIMIT_RTPRIO, &original) == 0);

        if (original.rlim_max == 0)
        {
            MESSAGE ("RLIMIT_RTPRIO's hard limit is 0, so this process can't use real-time priorities: skipped");
            return;
        }

        const int limitToTest = original.rlim_max == RLIM_INFINITY ? 50 : std::min (50, (int) original.rlim_max);
        rlimit lowered = original;
        lowered.rlim_cur = (rlim_t) limitToTest;
        REQUIRE (setrlimit (RLIMIT_RTPRIO, &lowered) == 0);

        bool succeeded = false;
        int policy = SCHED_OTHER;
        sched_param param {};

        // A new thread, so this one keeps its policy
        std::thread ([&]
                     {
                         succeeded = setCurrentThreadPriority (10);
                         pthread_getschedparam (pthread_self(), &policy, &param);
                     }).join();

        setrlimit (RLIMIT_RTPRIO, &original);

        CHECK (succeeded);
        CHECK (policy == SCHED_RR);

        // 99 when the process has CAP_SYS_NICE (e.g. root), as the limit doesn't apply then
        CHECK ((param.sched_priority == limitToTest || param.sched_priority == sched_get_priority_max (SCHED_RR)));
    }
}

} // namespace tracktion::inline graph

#endif
