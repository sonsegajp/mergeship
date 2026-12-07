// What Zelda Engine Studio makes beyond the map, from the project the Studio's Play button copies to
// <game>/zengine/project:
//  - NPCs with dialog trees: the mod's own actor (Ze_Npc) wearing an Ocarina of Time NPC's model, talking through
//    SoH's custom text (the OnOpenText hook), with choices, follow-up lines and actions (give an item, play a cutscene,
//    refill hearts, rupees);
//  - cutscenes: built at the moment they start into the game's own cutscene command format and played by z_demo.c
//    (camera path, Link's and the NPCs' cues, text boxes, screen fades, music), triggered when the map starts, when
//    Link walks into an area, or from a line of dialog;
//  - a composed song (a sequence the Studio compiles): wrapped as a sequence resource and given a free sequence slot,
//    then played as the map's music (ZeLevel::seqId) or from a cutscene.
// Imported models placed as props are baked into the room mesh by BuildLevel (ZeEngine.inc).
//
// Included by ZeEngine.inc inside namespace ZeEngine, after the level code.

namespace ZeStudio {

// ---------------------------------------------------------------------------------------------------------------
// NPC models (Ocarina of Time NPCs: skeleton, idle and walk animations, the face textures their draw code sets)

struct NpcModel {
    const char* name;
    s16 objectId;
    const char* skel;
    const char* idle;
    const char* walk; // (none: the idle animation while moving)
    const char* seg8;
    const char* seg9;
    const char* seg10;
    f32 scale;
    f32 height; // where Navi's target sits
};

static const NpcModel kNpcModels[] = {
    { "Saria", OBJECT_SA, gSariaSkel, gSariaWaitArmsToSideAnim, gSariaRunAnim, gSariaEyeOpenTex, gSariaEyeOpenTex,
      gSariaMouthClosedTex, 0.01f, 46.0f },
    { "Mido", OBJECT_MD, gMidoSkel, gMidoHandsOnHipsIdleAnim, gMidoWalkingAnim, gMidoEyeOpenTex, nullptr, nullptr, 0.01f,
      46.0f },
    { "Malon", OBJECT_MA1, gMalonChildSkel, gMalonChildIdleAnim, nullptr, gMalonChildEyeOpenTex,
      gMalonChildNeutralMouthTex, nullptr, 0.01f, 46.0f },
    { "Talon", OBJECT_TA, gTalonSkel, gTalonStandAnim, gTalonRunAnim, gTalonEyeOpenTex, gTalonHeadSkinTex, nullptr, 0.01f,
      70.0f },
    { "Dampe", OBJECT_TK, gDampeSkel, gDampeRestAnim, gDampeWalkAnim, gDampeEyeOpenTex, nullptr, nullptr, 0.01f, 60.0f },
    { "Goron", OBJECT_OF1D_MAP, gGoronSkel, gGoronAnim_004930, nullptr, gGoronCsEyeOpenTex, gGoronCsMouthNeutralTex,
      nullptr, 0.01f, 90.0f },
    { "Zora", OBJECT_ZO, gZoraSkel, gZoraIdleAnim, nullptr, gZoraEyeOpenTex, nullptr, nullptr, 0.01f, 80.0f },
};
static constexpr int kNpcModelCount = (int)(sizeof(kNpcModels) / sizeof(kNpcModels[0]));

static int NpcModelByName(const std::string& name) {
    for (int i = 0; i < kNpcModelCount; i++) {
        if (name == kNpcModels[i].name) {
            return i;
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Project data

struct Choice {
    std::string text, next;
};

struct Node {
    std::string id, text, next;
    std::string action; // "", "give", "cutscene", "heal", "rupees"
    int value = 0;      // the item (GetItemID), the cutscene's index, the rupees
    std::vector<Choice> choices;
};

struct Npc {
    std::string name;
    int model = 0;
    std::string start, repeat; // first talk, later talks (empty: the start again)
    std::vector<Node> nodes;
    bool talked = false;
    int channel = -1; // cutscene cue channel (npcActions[]): the first ten NPCs
    int cur = -1;     // the node on screen
};

struct CamKey {
    f32 f;
    f32 eye[3], at[3];
    f32 fov, roll;
};

struct Cue {
    int f0, f1;
    int type;      // 0 stand (placed at `from`), 1 walk from `from` to `to`
    bool fromHere; // start where the actor is when the cutscene begins
    f32 from[3], to[3];
    s16 rotY;
};

struct NpcTrack {
    int npc;
    std::vector<Cue> cues;
};

struct CsText {
    int f;
    std::string text;
};

struct CsFade {
    int f0, f1, type; // z_demo.c transition types: 10 from black, 11 to black, 5 from white, 1 to white
};

struct CsMusic {
    int f, f1;
    int type; // 0 play, 1 stop, 2 fade out
    int seq;  // -1: the composed song
};

enum Trigger { TRIG_NONE, TRIG_START, TRIG_ZONE, TRIG_TALK };

struct Cutscene {
    std::string name;
    int trigger = TRIG_NONE;
    f32 zone[4] = {}; // x0 z0 x1 z1
    bool once = true, played = false;
    bool inside = false; // (an area cutscene plays when Link walks in, not while he stays)
    int length = 90;
    std::vector<CamKey> cam;
    std::vector<Cue> link;
    std::vector<NpcTrack> npcs;
    std::vector<CsText> texts;
    std::vector<CsFade> fades;
    std::vector<CsMusic> music;
};

static std::vector<Npc> sNpcs;
static std::vector<Cutscene> sCutscenes;
static s16 sNpcActorId = -1;
static int sTalkNpc = -1;       // the NPC whose follow-up line opens next (TEXT_NEXT)
static int sTextToggle = 0;     // follow-up lines alternate between two ids
static std::vector<std::string> sCsTexts;
static std::vector<uint8_t> sCsData; // the running cutscene's commands (play->csCtx.segment)
static int sRunning = -1;
static int sStartDelay = -1;
static int sQueued = -1;
struct Song {
    std::vector<uint8_t> seq; // the compiled sequence (the Studio's Music tab)
    int font = 3;
    int slot = -1; // its sequence id once written
};
static std::vector<Song> sSongs;

static int SongSlot(int index) {
    return index >= 0 && index < (int)sSongs.size() ? sSongs[index].slot : -1;
}

enum : u16 { TEXT_NPC = 0x7E00, TEXT_NEXT = 0x7E80, TEXT_CS = 0x7EA0 };

static const u16 kNpcCueCmds[10] = { CS_CMD_SET_ACTOR_ACTION_1, CS_CMD_SET_ACTOR_ACTION_2, CS_CMD_SET_ACTOR_ACTION_3,
                                     CS_CMD_SET_ACTOR_ACTION_4, CS_CMD_SET_ACTOR_ACTION_5, CS_CMD_SET_ACTOR_ACTION_6,
                                     CS_CMD_SET_ACTOR_ACTION_7, CS_CMD_SET_ACTOR_ACTION_8, CS_CMD_SET_ACTOR_ACTION_9,
                                     CS_CMD_SET_ACTOR_ACTION_10 };

static void Vec3(const nlohmann::json& a, f32* out, f32 dx = 0, f32 dy = 0, f32 dz = 0) {
    out[0] = dx;
    out[1] = dy;
    out[2] = dz;
    if (a.is_array()) {
        for (size_t i = 0; i < 3 && i < a.size(); i++) {
            out[i] = a[i].get<f32>();
        }
    }
}

static std::vector<Cue> ReadCues(const nlohmann::json& arr) {
    std::vector<Cue> out;
    for (const auto& c : arr) {
        Cue q{};
        q.f0 = c.value("f0", 0);
        q.f1 = std::max(q.f0 + 1, c.value("f1", q.f0 + 30));
        q.type = c.value("type", std::string("stand")) == "walk" ? 1 : 0;
        q.fromHere = c.value("fromHere", false);
        Vec3(c.value("from", nlohmann::json::array()), q.from);
        Vec3(c.value("to", nlohmann::json::array()), q.to, q.from[0], q.from[1], q.from[2]);
        q.rotY = (s16)c.value("rotY", 0);
        out.push_back(q);
    }
    std::sort(out.begin(), out.end(), [](const Cue& a, const Cue& b) { return a.f0 < b.f0; });
    return out;
}

// Reads the Studio's NPCs, cutscenes and song from level.json (`dir`: the project folder). NPCs become actors of
// the level; their models' objects join the room's object list.
static void Load(const nlohmann::json& j, ZeLevel& lv, const std::filesystem::path& dir) {
    sNpcs.clear();
    sCutscenes.clear();
    sSongs.clear();
    sRunning = sQueued = -1;
    sStartDelay = -1;
    int index = 0;
    for (const auto& n : j.value("npcs", nlohmann::json::array())) {
        Npc npc;
        npc.name = n.value("name", std::string("NPC"));
        npc.model = NpcModelByName(n.value("model", std::string("Saria")));
        npc.start = n.value("start", std::string());
        npc.repeat = n.value("repeat", std::string());
        npc.channel = index < 10 ? index : -1;
        for (const auto& d : n.value("nodes", nlohmann::json::array())) {
            Node node;
            node.id = d.value("id", std::string());
            node.text = d.value("text", std::string());
            node.next = d.value("next", std::string());
            node.action = d.value("action", std::string());
            node.value = d.value("value", 0);
            for (const auto& c : d.value("choices", nlohmann::json::array())) {
                node.choices.push_back({ c.value("text", std::string()), c.value("next", std::string()) });
                if (node.choices.size() == 2) {
                    break; // (the game's two-way choice)
                }
            }
            npc.nodes.push_back(node);
        }
        if (sNpcActorId >= 0 && index < 0x40) {
            lv.actors.push_back({ sNpcActorId, (int16_t)index, n.value("x", 0.0f), n.value("y", 0.0f), n.value("z", 0.0f),
                                  (int16_t)n.value("rotY", 0) });
            const s16 obj = kNpcModels[npc.model].objectId;
            if (std::find(lv.objects.begin(), lv.objects.end(), obj) == lv.objects.end()) {
                lv.objects.push_back(obj);
            }
        }
        sNpcs.push_back(npc);
        index++;
    }
    for (const auto& c : j.value("cutscenes", nlohmann::json::array())) {
        Cutscene cs;
        cs.name = c.value("name", std::string("Cutscene"));
        const std::string trig = c.value("trigger", std::string("none"));
        cs.trigger = trig == "start" ? TRIG_START : trig == "zone" ? TRIG_ZONE : trig == "talk" ? TRIG_TALK : TRIG_NONE;
        const auto zone = c.value("zone", nlohmann::json::array());
        for (size_t i = 0; i < 4 && i < zone.size(); i++) {
            cs.zone[i] = zone[i].get<f32>();
        }
        cs.once = c.value("once", true);
        cs.length = std::clamp(c.value("length", 90), 2, 30000);
        for (const auto& k : c.value("camera", nlohmann::json::array())) {
            CamKey key{};
            key.f = k.value("f", 0.0f);
            Vec3(k.value("eye", nlohmann::json::array()), key.eye);
            Vec3(k.value("at", nlohmann::json::array()), key.at);
            key.fov = k.value("fov", 60.0f);
            key.roll = k.value("roll", 0.0f);
            cs.cam.push_back(key);
        }
        std::sort(cs.cam.begin(), cs.cam.end(), [](const CamKey& a, const CamKey& b) { return a.f < b.f; });
        cs.link = ReadCues(c.value("link", nlohmann::json::array()));
        for (const auto& t : c.value("npcs", nlohmann::json::array())) {
            NpcTrack tr;
            tr.npc = t.value("npc", 0);
            tr.cues = ReadCues(t.value("cues", nlohmann::json::array()));
            if (tr.npc >= 0 && tr.npc < 10 && !tr.cues.empty()) {
                cs.npcs.push_back(tr);
            }
        }
        for (const auto& t : c.value("text", nlohmann::json::array())) {
            cs.texts.push_back({ t.value("f", 0), t.value("text", std::string()) });
        }
        std::sort(cs.texts.begin(), cs.texts.end(), [](const CsText& a, const CsText& b) { return a.f < b.f; });
        for (const auto& f : c.value("fades", nlohmann::json::array())) {
            const std::string type = f.value("type", std::string("fromBlack"));
            const int code = type == "toBlack" ? 11 : type == "fromWhite" ? 5 : type == "toWhite" ? 1 : 10;
            const int f0 = f.value("f0", 0);
            cs.fades.push_back({ f0, std::max(f0 + 1, f.value("f1", f0 + 20)), code });
        }
        for (const auto& m : c.value("music", nlohmann::json::array())) {
            const std::string type = m.value("type", std::string("play"));
            const int f = m.value("f", 0);
            cs.music.push_back({ f, std::max(f + 1, m.value("f1", f + 60)),
                                 type == "stop" ? 1 : type == "fade" ? 2 : 0, m.value("seq", (int)NA_BGM_KOKIRI) });
        }
        sCutscenes.push_back(cs);
    }
    // the composed songs (the Studio's Music tab compiles each to a sequence file); "song": one, from before
    nlohmann::json songs = j.value("songs", nlohmann::json::array());
    if (songs.empty() && j.contains("song") && j["song"].is_object()) {
        songs.push_back(j["song"]);
    }
    for (const auto& sj : songs) {
        Song song;
        const auto file = dir / sj.value("file", std::string("music/song.seq"));
        std::ifstream in(file, std::ios::binary);
        if (in) {
            song.seq.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        } else {
            SPDLOG_ERROR("Zelda Engine: the song {} is missing", file.string());
        }
        song.font = sj.value("font", 3);
        sSongs.push_back(std::move(song)); // (an empty one keeps the others' numbers)
    }
    SPDLOG_INFO("Zelda Engine: {} NPCs, {} cutscenes, {} composed songs", sNpcs.size(), sCutscenes.size(),
                sSongs.size());
}

static int FindNode(const Npc& npc, const std::string& id) {
    for (size_t i = 0; i < npc.nodes.size(); i++) {
        if (npc.nodes[i].id == id) {
            return (int)i;
        }
    }
    return -1;
}

static bool NodeWaits(const Node& n) { // the box waits for the actor (a follow-up line or an action), not closing
    return n.choices.size() < 2 && (!n.next.empty() || !n.action.empty());
}

static void LoadText(std::string text, bool event, const std::vector<Choice>* choices) {
    const bool ask = choices != nullptr && choices->size() >= 2;
    if (event && !ask) {
        text += "\x0B"; // (end in the "event" state: the actor goes on)
    }
    CustomMessage msg(text);
    msg.AutoFormat();
    if (!ask) {
        msg.LoadIntoFont();
        return;
    }
    // a question: the two answers on the box's third and fourth lines, as the game's own yes/no boxes
    std::string s = msg.GetEnglish(MF_RAW);
    while (!s.empty() && s.back() == '\x02') {
        s.pop_back();
    }
    int line = 1;
    for (size_t i = 0; i < s.size(); i++) {
        const unsigned char c = (unsigned char)s[i];
        if (c == 0x01) {
            line++;
        } else if (c == 0x04 || c == 0x0C) {
            line = 1;
            i += c == 0x0C ? 1 : 0;
        } else if (c == 0x05 || c == 0x06 || c == 0x0E || c == 0x13 || c == 0x14 || c == 0x1E) {
            i += 1; // (a code with an operand byte)
        } else if (c == 0x07 || c == 0x11 || c == 0x12) {
            i += 2;
        }
    }
    if (line > 2) {
        s += "\x04"; // (no room under the question: a box of its own)
        line = 1;
    }
    while (line < 3) {
        s += "\x01";
        line++;
    }
    s += "\x1B\x05\x42" + (*choices)[0].text + "\x01" + (*choices)[1].text + "\x05\x40\x02";
    CustomMessage(s).LoadIntoFont();
}

// ---------------------------------------------------------------------------------------------------------------
// The NPC actor

struct ZeNpcActor {
    Actor actor;
    SkelAnime skel;
    ColliderCylinder col;
    s32 objIndex;
    s16 npc;
    u8 ready, talking, moving;
    s16 giveItem;
};

static ColliderCylinderInit sNpcCylinder = {
    { COLTYPE_NONE, AT_NONE, AC_NONE, OC1_ON | OC1_TYPE_ALL, OC2_TYPE_2, COLSHAPE_CYLINDER },
    { ELEMTYPE_UNK0, { 0x00000000, 0x00, 0x00 }, { 0x00000000, 0x00, 0x00 }, TOUCH_NONE, BUMP_NONE, OCELEM_ON },
    { 24, 50, 0, { 0, 0, 0 } },
};

static void NpcDraw(Actor* thisx, PlayState* play);

static void NpcInit(Actor* thisx, PlayState* play) {
    ZeNpcActor* self = (ZeNpcActor*)thisx;
    self->npc = thisx->params;
    if (self->npc < 0 || self->npc >= (s16)sNpcs.size()) {
        Actor_Kill(thisx);
        return;
    }
    const NpcModel& m = kNpcModels[sNpcs[self->npc].model];
    self->objIndex = Object_GetIndex(&play->objectCtx, m.objectId);
    if (self->objIndex < 0) {
        Actor_Kill(thisx);
        return;
    }
    Actor_SetScale(thisx, m.scale);
    ActorShape_Init(&thisx->shape, 0.0f, ActorShadow_DrawCircle, 24.0f);
    Collider_InitCylinder(play, &self->col);
    Collider_SetCylinder(play, &self->col, thisx, &sNpcCylinder);
    thisx->colChkInfo.mass = MASS_IMMOVABLE;
    thisx->targetMode = 6;
    thisx->textId = TEXT_NPC + self->npc;
    thisx->draw = nullptr; // (until its object is in)
}

static void NpcDestroy(Actor* thisx, PlayState* play) {
    ZeNpcActor* self = (ZeNpcActor*)thisx;
    Collider_DestroyCylinder(play, &self->col);
    if (self->ready) {
        SkelAnime_Free(&self->skel, play);
    }
}

static void NpcFinish(ZeNpcActor* self, const Node* n) {
    Npc& npc = sNpcs[self->npc];
    self->talking = 0;
    npc.talked = true;
    npc.cur = -1;
    if (n == nullptr) {
        return;
    }
    if (n->action == "give" && n->value > 0) {
        self->giveItem = (s16)n->value;
    } else if (n->action == "cutscene") {
        sQueued = n->value;
    } else if (n->action == "heal") {
        gSaveContext.health = gSaveContext.healthCapacity;
    } else if (n->action == "rupees") {
        Rupees_ChangeBy((s16)n->value);
    }
}

static void NpcGoTo(ZeNpcActor* self, PlayState* play, const std::string& id, const Node* from) {
    Npc& npc = sNpcs[self->npc];
    const int idx = id.empty() ? -1 : FindNode(npc, id);
    if (idx < 0) {
        Message_CloseTextbox(play);
        NpcFinish(self, from);
        return;
    }
    npc.cur = idx;
    sTalkNpc = self->npc;
    sTextToggle ^= 1;
    Message_ContinueTextbox(play, (u16)(TEXT_NEXT + sTextToggle));
}

static void NpcDialog(ZeNpcActor* self, PlayState* play) {
    Npc& npc = sNpcs[self->npc];
    if (npc.cur < 0 || npc.cur >= (int)npc.nodes.size()) {
        if (Actor_TextboxIsClosing(&self->actor, play)) {
            NpcFinish(self, nullptr);
        }
        return;
    }
    const Node n = npc.nodes[npc.cur]; // (a copy: NpcGoTo moves npc.cur)
    const u8 state = Message_GetState(&play->msgCtx);
    if (n.choices.size() >= 2) {
        if (state == TEXT_STATE_CHOICE && Message_ShouldAdvance(play)) {
            const Choice& c = n.choices[std::min<size_t>(play->msgCtx.choiceIndex, n.choices.size() - 1)];
            NpcGoTo(self, play, c.next, &n);
        }
    } else if (NodeWaits(n)) {
        if (state == TEXT_STATE_EVENT && Message_ShouldAdvance(play)) {
            if (!n.next.empty()) {
                NpcGoTo(self, play, n.next, &n);
            } else {
                Message_CloseTextbox(play);
                NpcFinish(self, &n);
            }
        }
    } else if (Actor_TextboxIsClosing(&self->actor, play)) {
        NpcFinish(self, &n);
    }
}

static void NpcUpdate(Actor* thisx, PlayState* play) {
    ZeNpcActor* self = (ZeNpcActor*)thisx;
    Npc& npc = sNpcs[self->npc];
    const NpcModel& m = kNpcModels[npc.model];
    if (!self->ready) {
        if (!Object_IsLoaded(&play->objectCtx, self->objIndex)) {
            return;
        }
        thisx->objBankIndex = (s8)self->objIndex;
        SkelAnime_InitFlex(play, &self->skel, (FlexSkeletonHeader*)m.skel, (AnimationHeader*)m.idle, nullptr, nullptr, 0);
        Animation_PlayLoop(&self->skel, (AnimationHeader*)m.idle);
        self->ready = 1;
        thisx->draw = NpcDraw;
    }
    // cutscene cues: placed or walking between two points over the cue's frames
    bool moving = false;
    CsCmdActorCue* cue = nullptr;
    if (play->csCtx.state != CS_STATE_IDLE && npc.channel >= 0) {
        cue = play->csCtx.npcActions[npc.channel];
    }
    if (cue != nullptr) {
        const f32 t = Environment_LerpWeight(cue->endFrame, cue->startFrame, play->csCtx.frames);
        thisx->world.pos.x = cue->startPos.x + (cue->endPos.x - cue->startPos.x) * t;
        thisx->world.pos.y = cue->startPos.y + (cue->endPos.y - cue->startPos.y) * t;
        thisx->world.pos.z = cue->startPos.z + (cue->endPos.z - cue->startPos.z) * t;
        thisx->shape.rot.y = thisx->world.rot.y = cue->rot.y;
        moving = cue->action == 2 && t < 1.0f &&
                 (cue->startPos.x != cue->endPos.x || cue->startPos.z != cue->endPos.z);
    }
    if (moving != (self->moving != 0)) {
        self->moving = moving;
        AnimationHeader* anim = (AnimationHeader*)((moving && m.walk != nullptr) ? m.walk : m.idle);
        Animation_Change(&self->skel, anim, 1.0f, 0.0f, Animation_GetLastFrame(anim), ANIMMODE_LOOP, -6.0f);
    }
    SkelAnime_Update(&self->skel);

    if (self->talking) {
        NpcDialog(self, play);
    } else if (Actor_ProcessTalkRequest(thisx, play)) {
        self->talking = 1;
    } else if (self->giveItem > 0) {
        if (Actor_HasParent(thisx, play)) {
            thisx->parent = nullptr;
            self->giveItem = 0;
        } else {
            Actor_OfferGetItem(thisx, play, self->giveItem, 2000.0f, 2000.0f);
        }
    } else if (play->csCtx.state == CS_STATE_IDLE && !npc.nodes.empty()) {
        Actor_OfferTalk(thisx, play, 100.0f);
    }
    thisx->focus.pos = thisx->world.pos;
    thisx->focus.pos.y += m.height;
    Collider_UpdateCylinder(thisx, &self->col);
    CollisionCheck_SetOC(play, &play->colChkCtx, &self->col.base);
}

static void NpcDraw(Actor* thisx, PlayState* play) {
    ZeNpcActor* self = (ZeNpcActor*)thisx;
    const NpcModel& m = kNpcModels[sNpcs[self->npc].model];
    GraphicsContext* gfxCtx = play->state.gfxCtx; // (no OPEN_DISPS: its frame-interpolation calls are C-only)
    Gfx_SetupDL_25Opa(gfxCtx);
    if (m.seg8 != nullptr) {
        gSPSegment(gfxCtx->polyOpa.p++, 0x08, (uintptr_t)SEGMENTED_TO_VIRTUAL(m.seg8));
    }
    if (m.seg9 != nullptr) {
        gSPSegment(gfxCtx->polyOpa.p++, 0x09, (uintptr_t)SEGMENTED_TO_VIRTUAL(m.seg9));
    }
    if (m.seg10 != nullptr) {
        gSPSegment(gfxCtx->polyOpa.p++, 0x0A, (uintptr_t)SEGMENTED_TO_VIRTUAL(m.seg10));
    }
    SkelAnime_DrawSkeletonOpa(play, &self->skel, nullptr, nullptr, thisx);
}

// ---------------------------------------------------------------------------------------------------------------
// Cutscenes

// The camera between keyframes: a Catmull-Rom curve through the eyes and the targets, the field of view and roll in
// straight lines (the Studio's preview does the same)
static void CamAt(const Cutscene& cs, f32 t, bool at, f32* out, f32& fov, f32& roll) {
    const auto& k = cs.cam;
    const size_t n = k.size();
    auto P = [&](size_t i) { return at ? k[i].at : k[i].eye; };
    if (t <= k[0].f || n == 1) {
        memcpy(out, P(0), sizeof(f32) * 3);
        fov = k[0].fov;
        roll = k[0].roll;
        return;
    }
    if (t >= k[n - 1].f) {
        memcpy(out, P(n - 1), sizeof(f32) * 3);
        fov = k[n - 1].fov;
        roll = k[n - 1].roll;
        return;
    }
    size_t i = 0;
    while (i + 1 < n && k[i + 1].f <= t) {
        i++;
    }
    const f32 span = std::max(1.0f, k[i + 1].f - k[i].f);
    const f32 u = (t - k[i].f) / span;
    const f32* p0 = P(i > 0 ? i - 1 : i);
    const f32* p1 = P(i);
    const f32* p2 = P(i + 1);
    const f32* p3 = P(i + 2 < n ? i + 2 : i + 1);
    const f32 u2 = u * u, u3 = u2 * u;
    for (int c = 0; c < 3; c++) {
        out[c] = 0.5f * ((2 * p1[c]) + (-p0[c] + p2[c]) * u + (2 * p0[c] - 5 * p1[c] + 4 * p2[c] - p3[c]) * u2 +
                         (-p0[c] + 3 * p1[c] - 3 * p2[c] + p3[c]) * u3);
    }
    fov = k[i].fov + (k[i + 1].fov - k[i].fov) * u;
    roll = k[i].roll + (k[i + 1].roll - k[i].roll) * u;
}

static s16 YawTo(const f32* from, const f32* to, s16 fallback) {
    const f32 dx = to[0] - from[0], dz = to[2] - from[2];
    if (std::fabs(dx) < 0.5f && std::fabs(dz) < 0.5f) {
        return fallback;
    }
    return (s16)(atan2f(dx, dz) * (32768.0f / 3.14159265f));
}

struct CsWriter {
    std::vector<uint8_t> b;
    int entries = 0;
    void W(s32 v) {
        Raw(&v, 4);
    }
    void Raw(const void* p, size_t n) {
        const uint8_t* q = (const uint8_t*)p;
        b.insert(b.end(), q, q + n);
    }
    void Pad(size_t n) {
        b.insert(b.end(), n, 0);
    }
};

static void WriteCues(CsWriter& w, s32 cmd, const std::vector<Cue>& cues, Vec3f here, u16 walkAction, u16 standAction,
                      int length) {
    std::vector<CsCmdActorCue> out;
    f32 last[3] = { here.x, here.y, here.z };
    for (size_t i = 0; i < cues.size(); i++) {
        const Cue& c = cues[i];
        f32 from[3], to[3];
        memcpy(from, c.fromHere ? last : c.from, sizeof(from));
        memcpy(to, c.type == 1 ? c.to : from, sizeof(to));
        CsCmdActorCue q;
        memset(&q, 0, sizeof(q));
        q.action = c.type == 1 ? walkAction : standAction;
        q.startFrame = (u16)c.f0;
        q.endFrame = (u16)c.f1;
        q.rot.y = c.type == 1 ? YawTo(from, to, c.rotY) : c.rotY;
        q.startPos.x = (s32)from[0];
        q.startPos.y = (s32)from[1];
        q.startPos.z = (s32)from[2];
        q.endPos.x = (s32)to[0];
        q.endPos.y = (s32)to[1];
        q.endPos.z = (s32)to[2];
        out.push_back(q);
        const int next = i + 1 < cues.size() ? cues[i + 1].f0 : length + 1;
        if (c.type == 1 && next > c.f1) {
            CsCmdActorCue st = q; // stand where the walk ended, facing the way it went
            st.action = standAction;
            st.startFrame = (u16)c.f1;
            st.endFrame = (u16)next;
            st.startPos = q.endPos;
            out.push_back(st);
        }
        memcpy(last, to, sizeof(last));
    }
    w.W(cmd);
    w.W((s32)out.size());
    for (const auto& q : out) {
        w.Raw(&q, sizeof(q));
    }
    w.entries++;
}

static void BuildCutscene(PlayState* play, const Cutscene& cs) {
    CsWriter w;
    w.W(0); // (entries, filled in at the end)
    w.W(cs.length);
    // camera: one point a frame (z_demo.c's spline steps half a point per call, eye then target: a point a frame)
    if (!cs.cam.empty()) {
        for (int pass = 0; pass < 2; pass++) {
            w.W(pass == 0 ? CS_CMD_CAM_EYE : CS_CMD_CAM_AT);
            CsCmdBase base = { 0, 0, (u16)(cs.length + 1) };
            w.Raw(&base, sizeof(base));
            w.Pad(8 - sizeof(base));
            const int count = cs.length + 6;
            for (int i = 0; i < count; i++) {
                f32 p[3], fov, roll;
                CamAt(cs, (f32)(i - 1), pass == 1, p, fov, roll);
                CutsceneCameraPoint pt;
                memset(&pt, 0, sizeof(pt));
                pt.continueFlag = (i == count - 1) ? CS_CMD_STOP : CS_CMD_CONTINUE;
                pt.cameraRoll = (s8)std::clamp(roll / 1.40625f, -127.0f, 127.0f); // (the Studio's degrees: 256/65536 turns a unit)
                pt.nextPointFrame = 2;
                pt.viewAngle = fov;
                pt.pos.x = (s16)std::lround(p[0]);
                pt.pos.y = (s16)std::lround(p[1]);
                pt.pos.z = (s16)std::lround(p[2]);
                w.Raw(&pt, sizeof(pt));
            }
            w.entries++;
        }
    }
    // Link (cue 2: walk from the start to the end position over the cue; cue 5: stand at the start position)
    if (!cs.link.empty()) {
        WriteCues(w, CS_CMD_SET_PLAYER_ACTION, cs.link, GET_PLAYER(play)->actor.world.pos, 2, 5, cs.length);
    }
    // NPCs (Ze_Npc reads its channel: 2 walk, 1 stand)
    for (const auto& t : cs.npcs) {
        Vec3f here = { 0, 0, 0 };
        for (Actor* a = play->actorCtx.actorLists[ACTORCAT_NPC].head; a != nullptr; a = a->next) {
            if (a->id == sNpcActorId && a->params == t.npc) {
                here = a->world.pos;
            }
        }
        WriteCues(w, kNpcCueCmds[t.npc], t.cues, here, 2, 1, cs.length);
    }
    // text boxes (the cutscene waits on each until it is closed)
    sCsTexts.clear();
    if (!cs.texts.empty()) {
        w.W(CS_CMD_TEXTBOX);
        w.W((s32)std::min<size_t>(cs.texts.size(), 0x40));
        for (size_t i = 0; i < cs.texts.size() && i < 0x40; i++) {
            CsCmdTextbox t = { (u16)(TEXT_CS + i), (u16)cs.texts[i].f, (u16)(cs.texts[i].f + 8), 0, 0xFFFF, 0xFFFF };
            w.Raw(&t, sizeof(t));
            sCsTexts.push_back(cs.texts[i].text);
        }
        w.entries++;
    }
    for (const auto& f : cs.fades) {
        w.W(CS_CMD_SCENE_TRANS_FX);
        w.W(1);
        CsCmdBase base = { (u16)f.type, (u16)f.f0, (u16)f.f1 };
        w.Raw(&base, sizeof(base));
        w.Pad(8 - sizeof(base));
        w.entries++;
    }
    for (const auto& m : cs.music) {
        const s32 cmd = m.type == 1 ? CS_CMD_STOPBGM : m.type == 2 ? CS_CMD_FADEBGM : CS_CMD_PLAYBGM;
        const int seq = m.seq < 0 ? SongSlot(-1 - m.seq) : m.seq;
        if (seq < 0 && m.type == 0) {
            continue;
        }
        w.W(cmd);
        w.W(1);
        CsCmdBase base = { (u16)(m.type == 2 ? 0 : seq + 1), (u16)m.f, (u16)(m.type == 2 ? m.f1 : m.f + 1) };
        w.Raw(&base, sizeof(base));
        w.Pad(48 - sizeof(base));
        w.entries++;
    }
    w.W(-1);
    memcpy(w.b.data(), &w.entries, 4);
    sCsData = std::move(w.b);
}

static void StartCutscene(PlayState* play, int index) {
    if (index < 0 || index >= (int)sCutscenes.size() || play->csCtx.state != CS_STATE_IDLE ||
        gSaveContext.cutsceneTrigger != 0) {
        return;
    }
    Cutscene& cs = sCutscenes[index];
    BuildCutscene(play, cs);
    play->csCtx.segment = sCsData.data();
    gSaveContext.cutsceneTrigger = 1;
    cs.played = true;
    sRunning = index;
    SPDLOG_INFO("Zelda Engine: cutscene \"{}\" ({} frames)", cs.name, cs.length);
}

// Studio cutscenes from the outside (the harness: "cutscene <n>")
void PlayCutscene(int index) {
    if (gPlayState != nullptr) {
        StartCutscene(gPlayState, index);
    }
}

static void FrameUpdate() {
    PlayState* play = gPlayState;
    if (play == nullptr || play->sceneNum != SCENE_SASATEST) {
        return;
    }
    if (sRunning >= 0 && play->csCtx.state == CS_STATE_IDLE && gSaveContext.cutsceneTrigger == 0) {
        // over: the letterbox, the screen fill and the HUD back to play
        sRunning = -1;
        Letterbox_SetSizeTarget(0);
        play->envCtx.fillScreen = false;
        Interface_ChangeHudVisibilityMode(HUD_VISIBILITY_ALL);
    }
    if (play->csCtx.state != CS_STATE_IDLE || gSaveContext.cutsceneTrigger != 0 ||
        Message_GetState(&play->msgCtx) != TEXT_STATE_NONE || play->frameAdvCtx.enabled) {
        return;
    }
    if (sStartDelay > 0 && --sStartDelay == 0) {
        for (size_t i = 0; i < sCutscenes.size(); i++) {
            if (sCutscenes[i].trigger == TRIG_START && !sCutscenes[i].played) {
                StartCutscene(play, (int)i);
                return;
            }
        }
    }
    if (sQueued >= 0 && !Player_InCsMode(play)) {
        const int q = sQueued;
        sQueued = -1;
        StartCutscene(play, q);
        return;
    }
    Player* player = GET_PLAYER(play);
    if (player == nullptr || Player_InCsMode(play)) {
        return;
    }
    const Vec3f& p = player->actor.world.pos;
    for (size_t i = 0; i < sCutscenes.size(); i++) {
        Cutscene& cs = sCutscenes[i];
        if (cs.trigger != TRIG_ZONE) {
            continue;
        }
        const f32 x0 = std::min(cs.zone[0], cs.zone[2]), x1 = std::max(cs.zone[0], cs.zone[2]);
        const f32 z0 = std::min(cs.zone[1], cs.zone[3]), z1 = std::max(cs.zone[1], cs.zone[3]);
        const bool in = p.x >= x0 && p.x <= x1 && p.z >= z0 && p.z <= z1;
        const bool entered = in && !cs.inside;
        cs.inside = in;
        if (entered && !(cs.once && cs.played)) {
            StartCutscene(play, (int)i);
            return;
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// The composed songs: sequence resources in the level's folder archive, each in a free sequence slot

static void WriteSongs(const std::filesystem::path& root) {
    if (sequenceMap == nullptr) {
        return;
    }
    // the medium and cache policy of an original song
    u8 medium = 2, cache = 2;
    if (sequenceMap[NA_BGM_KOKIRI] != nullptr) {
        SequenceData orig = ResourceMgr_LoadSeqByName(sequenceMap[NA_BGM_KOKIRI]);
        medium = orig.medium;
        cache = orig.cachePolicy;
    }
    static std::vector<int> sOurSlots; // (slots this mod filled at an earlier boot of the map: reused)
    size_t next = 0x6E;
    for (size_t k = 0; k < sSongs.size(); k++) {
        Song& song = sSongs[k];
        song.slot = -1;
        if (song.seq.empty()) {
            continue;
        }
        // a free slot the game's 8-bit sequence ids can name (after the original sequences)
        const std::string path = "zengine/music/song" + std::to_string(k);
        for (size_t id = next; id < 0x7F && id < sequenceMapSize + 0xF; id++) {
            const bool ours = std::find(sOurSlots.begin(), sOurSlots.end(), (int)id) != sOurSlots.end();
            if (sequenceMap[id] == nullptr || ours) {
                song.slot = (int)id;
                next = id + 1;
                break;
            }
        }
        if (song.slot < 0) {
            SPDLOG_ERROR("Zelda Engine: no free sequence slot for song {}", k + 1);
            continue;
        }
        std::vector<uint8_t> out(0x40, 0);
        auto put32 = [&](size_t at, uint32_t v) {
            for (int i = 0; i < 4; i++) {
                out[at + i] = (uint8_t)(v >> (8 * i));
            }
        };
        put32(4, 0x4F534551); // 'OSEQ'
        put32(8, 2);          // version 2
        put32(0x0C, 0xDEADBEEF);
        put32(0x10, 0xDEADBEEF);
        auto add32 = [&](uint32_t v) {
            for (int i = 0; i < 4; i++) {
                out.push_back((uint8_t)(v >> (8 * i)));
            }
        };
        add32((uint32_t)song.seq.size());
        out.insert(out.end(), song.seq.begin(), song.seq.end());
        out.push_back((uint8_t)song.slot);
        out.push_back(medium);
        out.push_back(cache);
        add32(1);
        out.push_back((uint8_t)song.font);
        WriteFile(root / path, out);
        if (sequenceMap[song.slot] == nullptr || strcmp(sequenceMap[song.slot], path.c_str()) != 0) {
            char* copy = (char*)malloc(path.size() + 1); // (the audio code frees the map's strings)
            memcpy(copy, path.c_str(), path.size() + 1);
            sequenceMap[song.slot] = copy; // (its load status stays "always loaded", as SoH sets every slot)
        }
        if (std::find(sOurSlots.begin(), sOurSlots.end(), song.slot) == sOurSlots.end()) {
            sOurSlots.push_back(song.slot);
        }
        SPDLOG_INFO("Zelda Engine: song {} is sequence 0x{:X} (font {})", k + 1, song.slot, song.font);
    }
}

static void Register() {
    ActorDBInit e;
    e.name = "Ze_Npc";
    e.desc = "Zelda Engine Studio NPC";
    e.category = ACTORCAT_NPC;
    e.flags = ACTOR_FLAG_ATTENTION_ENABLED | ACTOR_FLAG_FRIENDLY | ACTOR_FLAG_UPDATE_CULLING_DISABLED;
    e.objectId = OBJECT_GAMEPLAY_KEEP;
    e.instanceSize = sizeof(ZeNpcActor);
    e.init = NpcInit;
    e.destroy = NpcDestroy;
    e.update = NpcUpdate;
    e.draw = NpcDraw;
    sNpcActorId = (s16)ActorDB::Instance->AddEntry(e).entry.id;

    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnOpenText>([](uint16_t* textId,
                                                                               bool* loadFromMessageTable) {
        const u16 id = *textId;
        if (id >= TEXT_NPC && id < TEXT_NPC + 0x40 && (size_t)(id - TEXT_NPC) < sNpcs.size()) {
            Npc& npc = sNpcs[id - TEXT_NPC];
            int idx = FindNode(npc, (npc.talked && !npc.repeat.empty()) ? npc.repeat : npc.start);
            if (idx < 0 && !npc.nodes.empty()) {
                idx = 0;
            }
            npc.cur = idx;
            if (idx < 0) {
                LoadText("...", false, nullptr);
            } else {
                const Node& n = npc.nodes[idx];
                LoadText(n.text, NodeWaits(n), &n.choices);
            }
            *loadFromMessageTable = false;
        } else if ((id == TEXT_NEXT || id == TEXT_NEXT + 1) && sTalkNpc >= 0 && sTalkNpc < (int)sNpcs.size()) {
            const Npc& npc = sNpcs[sTalkNpc];
            if (npc.cur >= 0 && npc.cur < (int)npc.nodes.size()) {
                const Node& n = npc.nodes[npc.cur];
                LoadText(n.text, NodeWaits(n), &n.choices);
                *loadFromMessageTable = false;
            }
        } else if (id >= TEXT_CS && id < TEXT_CS + 0x40 && (size_t)(id - TEXT_CS) < sCsTexts.size()) {
            LoadText(sCsTexts[id - TEXT_CS], false, nullptr);
            *loadFromMessageTable = false;
        }
    });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnGameFrameUpdate>([]() { FrameUpdate(); });
    GameInteractor::Instance->RegisterGameHook<GameInteractor::OnSceneInit>([](int16_t sceneNum) {
        if (sceneNum == SCENE_SASATEST) {
            sRunning = -1;
            sQueued = -1;
            sStartDelay = 24; // (the map's opening cutscene, once the scene is up)
        }
    });
}

} // namespace ZeStudio
