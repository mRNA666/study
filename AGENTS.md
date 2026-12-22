# UE5game long-term collaboration rules

- Work within `E:\UEProjects\study`. Read relevant technical handover documents in `Docs` and inspect the current source/configuration before fixing a bug.
- Implement the requested fix directly in code; keep changes scoped, preserve existing behavior and user changes. Compile/build the UE project and perform requested rendering/build-only operations as appropriate. Inspect compiler errors and fix them.
- Do NOT run gameplay, PIE, standalone, automation/unit/integration tests, test scripts, or any other runtime validation. The user performs all testing. A successful compile is not a gameplay test; never claim a bug is verified in-game.
- UE editor operations for implementation, asset editing, baking and rendering are permitted. Never start PIE, standalone gameplay, a test scene or automated tests; the user owns all runtime testing.
- On completion, report the changed files, root cause, fix, compilation result and any remaining editor operations or checks for the user. Wait for the user's feedback before further bug fixes.
- For onboarding or investigation alone, read files and perform static inspection; do not alter game logic or compile unless a change/build is requested.
- Do not stage, commit, or push project files unless the user explicitly requests it. Do not expand scope into deferred mine types or other unrequested features.
- Primary architecture source: `Docs/技术交接-M2联机与矿洞.md`, `Docs/M2-Camp联机与主菜单说明.md` section 11, and `README.md`; older documents may describe superseded layouts and test flows. Compare them against current code and current Git HEAD.
- Compile with `D:\UE5\UE_5.9\Engine\Build\BatchFiles\Build.bat studyEditor Win64 Development -Project=E:\UEProjects\study\study.uproject -WaitMutex -FromMsBuild`. Asset baking via the existing `StudyMineTemplateBake` commandlet is permitted when the mine template needs regeneration; never run smoke scripts or game/server instances automatically.
