    if (spu_task_slots_enabled()) {
        if (!spu_task_slots_submit(&s_spu_slots, &j->slot_item, spu_async_pool_run, j)) {
            free(j);
            return 0;
        }
        const unsigned long long n = __atomic_add_fetch(&s_spu_task_pool_tasks, 1, __ATOMIC_RELAXED);
        if (n == 1 || n % 2000 == 0) {
            char line[512];
            spu_task_slots_stats(&s_spu_slots, line, sizeof line, 0);
            fprintf(stderr, "[spu_workload] task pool: tasks=%llu slots: %s", n, line);
        }
        return 1;
    }
