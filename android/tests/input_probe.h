// Copyright 2026 Nick Kennedy. SPDX-License-Identifier: BSL-1.0
// Real OpenXR actions shared by the Android ELF and native-control workloads.
extern int fflush(void *);
#define INPUT_PROCS(X) X(StringToPath) X(PathToString) X(CreateActionSet) X(DestroyActionSet) \
 X(CreateAction) X(CreateActionSpace) X(SuggestInteractionProfileBindings) X(AttachSessionActionSets) \
 X(SyncActions) X(GetCurrentInteractionProfile) X(GetActionStateFloat) X(GetActionStateBoolean) \
 X(GetActionStateVector2f) X(GetActionStatePose) X(LocateSpace) X(DestroySpace)
#define INPUT_DECLARE(n) static PFN_xr##n input_##n;
INPUT_PROCS(INPUT_DECLARE)
static XrActionSet input_set;
static XrAction input_actions[6];
static XrPath input_hands[2];
static XrSpace input_spaces[2][2];
static unsigned input_phase, input_changed;

static int input_init(PFN_xrGetInstanceProcAddr get, XrInstance instance, XrSession session) {
#define INPUT_GET(n) if (get(instance, "xr" #n, (PFN_xrVoidFunction *)&input_##n) != XR_SUCCESS || !input_##n) return 0;
    INPUT_PROCS(INPUT_GET)
#undef INPUT_GET
#define INPUT_OK(call) do { XrResult r_ = (call); if (r_ != XR_SUCCESS) { printf("quest-input: FAIL %s result=%d\n", #call, r_); return 0; } } while (0)
    INPUT_OK(input_StringToPath(instance, "/user/hand/left", &input_hands[0]));
    INPUT_OK(input_StringToPath(instance, "/user/hand/right", &input_hands[1]));
    XrActionSetCreateInfo set_info = {.type = XR_TYPE_ACTION_SET_CREATE_INFO,
        .actionSetName = "quest_input_probe", .localizedActionSetName = "Quest Input Probe"};
    INPUT_OK(input_CreateActionSet(instance, &set_info, &input_set));
    const char *names[] = {"trigger", "squeeze", "stick", "button", "grip", "aim"};
    XrActionType types[] = {XR_ACTION_TYPE_FLOAT_INPUT, XR_ACTION_TYPE_FLOAT_INPUT,
        XR_ACTION_TYPE_VECTOR2F_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_POSE_INPUT, XR_ACTION_TYPE_POSE_INPUT};
    XrActionSuggestedBinding bindings[12];
    const char *paths[2][6] = {
        {"/user/hand/left/input/trigger/value", "/user/hand/left/input/squeeze/value", "/user/hand/left/input/thumbstick",
         "/user/hand/left/input/x/click", "/user/hand/left/input/grip/pose", "/user/hand/left/input/aim/pose"},
        {"/user/hand/right/input/trigger/value", "/user/hand/right/input/squeeze/value", "/user/hand/right/input/thumbstick",
         "/user/hand/right/input/a/click", "/user/hand/right/input/grip/pose", "/user/hand/right/input/aim/pose"}};
    for (unsigned a = 0; a < 6; a++) {
        XrActionCreateInfo info = {.type = XR_TYPE_ACTION_CREATE_INFO, .actionType = types[a],
            .countSubactionPaths = 2, .subactionPaths = input_hands};
        // Names are short ASCII; no libc/varargs ABI dependency is needed here.
        for (unsigned j = 0; names[a][j]; j++) info.actionName[j] = info.localizedActionName[j] = names[a][j];
        INPUT_OK(input_CreateAction(input_set, &info, &input_actions[a]));
        for (unsigned h = 0; h < 2; h++) {
            bindings[h * 6 + a].action = input_actions[a];
            INPUT_OK(input_StringToPath(instance, paths[h][a], &bindings[h * 6 + a].binding));
        }
    }
    XrPath profile;
    INPUT_OK(input_StringToPath(instance, "/interaction_profiles/oculus/touch_controller", &profile));
    XrInteractionProfileSuggestedBinding suggest = {.type = XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING,
        .interactionProfile = profile, .countSuggestedBindings = 12, .suggestedBindings = bindings};
    INPUT_OK(input_SuggestInteractionProfileBindings(instance, &suggest));
    XrSessionActionSetsAttachInfo attach = {.type = XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO,
        .countActionSets = 1, .actionSets = &input_set};
    INPUT_OK(input_AttachSessionActionSets(session, &attach));
    for (unsigned h = 0; h < 2; h++) for (unsigned a = 0; a < 2; a++) {
        XrActionSpaceCreateInfo space = {.type = XR_TYPE_ACTION_SPACE_CREATE_INFO,
            .action = input_actions[4 + a], .subactionPath = input_hands[h], .poseInActionSpace.orientation.w = 1};
        INPUT_OK(input_CreateActionSpace(session, &space, &input_spaces[h][a]));
    }
    printf("quest-input: ready\n"); fflush(NULL);
    return 1;
}

static int input_near(float a, float b) { float d = a - b; return d > -0.005f && d < 0.005f; }

static int input_tick(XrInstance instance, XrSession session, XrSpace local, XrTime time) {
    XrActiveActionSet active = {.actionSet = input_set};
    XrActionsSyncInfo sync = {.type = XR_TYPE_ACTIONS_SYNC_INFO, .countActiveActionSets = 1, .activeActionSets = &active};
    INPUT_OK(input_SyncActions(session, &sync));
    // Sender advances only after this receiver has observed a complete phase.
    if (input_phase >= 5) return 1;
    static const float trigger[5][2] = {{0, 0}, {.25f, .75f}, {.75f, .25f}, {0, 0}, {.1f, .4f}};
    static const float squeeze[5][2] = {{0, 0}, {.2f, .6f}, {.6f, .2f}, {0, 0}, {.3f, .7f}};
    static const float sticks[5][2][2] = {{{0,0},{0,0}}, {{-.5f,.25f},{.5f,-.25f}}, {{.5f,-.25f},{-.5f,.25f}}, {{0,0},{0,0}}, {{0,0},{0,0}}};
    int match = 1;
    for (unsigned h = 0; h < 2; h++) {
        int enabled = !(input_phase == 3 && h == 1);
        XrActionStateGetInfo gi = {.type = XR_TYPE_ACTION_STATE_GET_INFO, .subactionPath = input_hands[h]};
        XrActionStateFloat tr = {.type = XR_TYPE_ACTION_STATE_FLOAT}, sq = {.type = XR_TYPE_ACTION_STATE_FLOAT};
        XrActionStateVector2f st = {.type = XR_TYPE_ACTION_STATE_VECTOR2F};
        XrActionStateBoolean bt = {.type = XR_TYPE_ACTION_STATE_BOOLEAN};
        gi.action = input_actions[0]; INPUT_OK(input_GetActionStateFloat(session, &gi, &tr));
        gi.action = input_actions[1]; INPUT_OK(input_GetActionStateFloat(session, &gi, &sq));
        gi.action = input_actions[2]; INPUT_OK(input_GetActionStateVector2f(session, &gi, &st));
        gi.action = input_actions[3]; INPUT_OK(input_GetActionStateBoolean(session, &gi, &bt));
        if (tr.changedSinceLastSync) input_changed |= 1;
        if (bt.changedSinceLastSync && bt.currentState) input_changed |= 2;
        if (bt.changedSinceLastSync && !bt.currentState) input_changed |= 4;
        int expected_button = (input_phase == 1 && h == 0) || (input_phase == 2 && h == 1);
        match &= (int)tr.isActive == enabled && (int)sq.isActive == enabled && (int)st.isActive == enabled && (int)bt.isActive == enabled;
        match &= input_near(tr.currentState, trigger[input_phase][h]) && input_near(sq.currentState, squeeze[input_phase][h]);
        match &= input_near(st.currentState.x, sticks[input_phase][h][0]) && input_near(st.currentState.y, sticks[input_phase][h][1]);
        match &= (int)bt.currentState == expected_button;
        for (unsigned a = 0; a < 2; a++) {
            XrActionStatePose pose = {.type = XR_TYPE_ACTION_STATE_POSE};
            gi.action = input_actions[4 + a]; INPUT_OK(input_GetActionStatePose(session, &gi, &pose));
            XrSpaceLocation location = {.type = XR_TYPE_SPACE_LOCATION};
            INPUT_OK(input_LocateSpace(input_spaces[h][a], local, time, &location));
            unsigned valid = (location.locationFlags & (XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) ==
                (XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT);
            match &= (int)pose.isActive == enabled && (int)valid == enabled;
            if (enabled) {
                float x = (input_phase == 4 ? .4f : input_phase == 3 ? .35f : .25f) * (h ? 1 : -1);
                match &= input_near(location.pose.position.x, x) && input_near(location.pose.position.y, -.4f) &&
                    input_near(location.pose.position.z, -.4f) && input_near(location.pose.orientation.w, 1);
            }
        }
        // Print a bounded census for diagnosing native runtime mappings.
        static unsigned debug_count;
        if (debug_count++ < 12) {
            printf("quest-input: sample phase=%u hand=%u active=%u trigger=%.3f squeeze=%.3f stick=%.3f,%.3f button=%u\n",
                input_phase, h, tr.isActive, tr.currentState, sq.currentState, st.currentState.x, st.currentState.y, bt.currentState);
            fflush(NULL);
        }
    }
    if (match) {
        for (unsigned h = 0; h < 2; h++) {
            XrInteractionProfileState state = {.type = XR_TYPE_INTERACTION_PROFILE_STATE};
            INPUT_OK(input_GetCurrentInteractionProfile(session, input_hands[h], &state));
            char name[256]; uint32_t count = 0;
            INPUT_OK(input_PathToString(instance, state.interactionProfile, sizeof(name), &count, name));
            printf("quest-input: profile hand=%u path=%s\n", h, name);
        }
        printf("quest-input: observed phase=%u\n", input_phase++); fflush(NULL);
    }
    return 1;
}

static int input_finish(void) {
    printf("quest-input: result phases=%u changed_mask=%u\n", input_phase, input_changed); fflush(NULL);
    return input_phase == 5 && input_changed == 7;
}

static void input_destroy_spaces(void) {
    for (unsigned h = 0; h < 2; h++) for (unsigned a = 0; a < 2; a++)
        if (input_spaces[h][a] && input_DestroySpace) input_DestroySpace(input_spaces[h][a]);
}
#undef INPUT_OK
