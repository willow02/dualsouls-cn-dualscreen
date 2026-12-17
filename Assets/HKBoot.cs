using System;
using System.Collections;
using System.IO;
using UnityEngine;

// ============================================================================================
// [BOOT] First-run asset provisioning + the app's real entry point.
//
// WHY THIS EXISTS
// The game data ships as an OBB (Unity "split application binary"): the APK holds code + the
// first scene, the OBB holds everything else. The user supplies their own Hollow Knight copy
// and the OBB is reconstructed on-device from it, so a fresh install has NO OBB yet.
//
// Unity's player mounts the OBB during native startup, before any managed code runs. Until
// this file existed, a missing/mismatched OBB produced a SILENT BLACK SCREEN (the engine came
// up, then HK's own boot threw TypeInitializationException: TeamCherry.Localization.Language
// and looped "Couldn't find a Game Manager" forever). There was no message and no way out.
//
// The fix is structural: scene 0 is OUR scene (HKBoot.unity — empty, contains no Hollow Knight
// content whatsoever), so the engine always reaches managed code with a working screen even
// when no game data exists at all. From there we either hand off to the game (scene 1) or run
// the setup UI. Nothing of HK's is touched until the data is verified present.
//
// SETUP FLOW
//   no OBB / bad OBB  ->  pick your Hollow Knight folder  ->  pick the patch  ->  reconstruct
//   the OBB into our own obb dir (needs no storage permission)  ->  verify  ->  restart.
// A prebuilt OBB (made with xdelta3 on a PC or in Termux) can be selected directly instead.
// ============================================================================================
public class HKBoot : MonoBehaviour
{
    // Set at release time so the app can tell "correct data" from "some other build's data".
    // Empty => size-only checking (development builds).
    public const string EXPECTED_OBB_SHA256 = "";
    public const long   EXPECTED_OBB_SIZE   = 0;

    // True while the setup UI owns the screen: HKDualScreen sits out so the two don't fight
    // over the bottom panel, and so its per-frame work can't log against a game that isn't there.
    public static bool SetupActive { get; private set; }

    // The screen is a HUB, not a wizard: every action is visible at once, each shows whether it is
    // done, and it is shown on every launch (not only when something is broken) so the same place
    // always answers "what state is my install in, and what can I do about it".
    public enum Stage { Hub, Busy, Failed }
    Stage stage = Stage.Hub;
    string detail = "";          // what the current job is doing
    string error = "";           // failure text, shown until dismissed
    float progress;              // 0..1 for the Busy bar
    string obbPath, obbDir;
    GUIStyle hStyle, bStyle, sStyle, okStyle, dimStyle, sepStyle;

    // Persisted picks (PlayerPrefs + persistable SAF grants) so the ticks survive a restart.
    public const string PP_SRC_URI    = "hk_src_uri";
    public const string PP_SRC_PREFIX = "hk_src_prefix";
    public const string PP_SRC_INFO   = "hk_src_info";     // e.g. "1761 files, 4.8 GB"
    public const string PP_PATCH_URI  = "hk_patch_uri";
    public const string PP_PATCH_INFO = "hk_patch_info";   // e.g. "hk-android-gog.xdelta, 667 MB"

    public string SrcUri     { get { return PlayerPrefs.GetString(PP_SRC_URI, ""); } }
    public string SrcPrefix  { get { return PlayerPrefs.GetString(PP_SRC_PREFIX, ""); } }
    public string PatchUri   { get { return PlayerPrefs.GetString(PP_PATCH_URI, ""); } }
    public bool HasFolder    { get { return SrcUri.Length > 0; } }
    public bool HasPatch     { get { return PatchUri.Length > 0; } }
    public bool HasGameData  { get; private set; }
    string dataStatus = "";
    // Which destination the menu is showing. Stage.Busy/Failed overlay all of them.
    enum Page { Menu, Import, Saves, Mods }
    Page page = Page.Menu;
    Vector2 scroll;
    bool cancellable;   // Busy stage is only waiting on the system picker -> offer a way back

    static string bootObbPath, bootObbDir, bootWhy;
    static bool bootDataOk;   // was the data usable when the PROCESS started? (see StartGame)

    // Written to persistentDataPath once game data is successfully installed. Android's
    // "Clear storage" wipes persistentDataPath but does NOT reliably wipe the obb directory, which
    // would otherwise leave a half-configured app: data present, everything that described it gone.
    // Requiring this stamp makes "Clear storage" behave exactly like a fresh install — the orphaned
    // data is removed and setup starts over. (Saves live in persistentDataPath too, so Clear storage
    // already discards those; this just makes the game data agree.)
    public static string StampPath { get { return Path.Combine(Application.persistentDataPath, "hk_data_stamp.txt"); } }
    public static string StampFor(long len) { return (EXPECTED_OBB_SHA256.Length == 64 ? EXPECTED_OBB_SHA256 : "nohash") + ":" + len; }

    // Unity's player looks for exactly main.<versionCode>.<package>.obb, so bundleVersionCode is
    // pinned to 1 forever (see HKBuild.cs) to keep that name permanent. If a differently-named
    // main.*.obb turns up anyway — a manual copy, or data from a build that bumped the code — adopt
    // it by renaming rather than showing "no game data" next to an 800 MB file that is right there.
    static void AdoptStrayObb()
    {
        try
        {
            if (string.IsNullOrEmpty(bootObbDir) || !Directory.Exists(bootObbDir)) return;
            if (File.Exists(bootObbPath)) return;
            var found = Directory.GetFiles(bootObbDir, "main.*.obb");
            for (int i = 0; i < found.Length; i++)
            {
                if (new FileInfo(found[i]).Length < 64L * 1024 * 1024) continue;   // ignore stubs/partials
                File.Move(found[i], bootObbPath);
                Debug.Log($"HKBoot: adopted '{Path.GetFileName(found[i])}' as '{Path.GetFileName(bootObbPath)}'");
                return;
            }
        }
        catch (Exception e) { Debug.Log($"HKBoot: adopt failed {e.Message}"); }
    }

    // Runs BEFORE the first scene loads and decides, synchronously, whether this process is going
    // to be a game or a setup session. Deciding here (not in Start) matters: HKDualScreen and the
    // input bridge check SetupActive when they boot, and they must see the final answer.
    [RuntimeInitializeOnLoadMethod(RuntimeInitializeLoadType.BeforeSceneLoad)]
    static void Boot()
    {
        if (Application.platform != RuntimePlatform.Android) return;
        // Before the game can read a save: recover a complete .new that HK wrote
        // but failed to publish, without touching any fresh, successful save.
        try { HKSaves.RecoverPendingSaves(); }
        catch (Exception e) { Debug.LogError("HKBoot: save recovery failed " + e); }
        ResolveObbPathStatic();
        AdoptStrayObb();
        bootDataOk = ObbLooksValidStatic(out bootWhy);
        // The hub is shown on EVERY launch, so the companion always waits for "Start game" rather
        // than deciding for itself at process start.
        SetupActive = true;
        Debug.Log(bootDataOk ? "HKBoot: game data OK" : $"HKBoot: game data not usable ({bootWhy})");
        var go = new GameObject("HKBoot");
        DontDestroyOnLoad(go);
        go.AddComponent<HKBoot>();
    }

    void Start()
    {
        obbPath = bootObbPath; obbDir = bootObbDir;
        HasGameData = bootDataOk;
        HKUpdate.Begin(this);   // one background release check per session; result shows in the hub
        dataStatus = bootDataOk ? DescribeInstalledData() : bootWhy;
        // A camera of our own: scene 0 is empty, so without this the screen shows undefined
        // garbage from whatever was last in the framebuffer.
        var cam = new GameObject("HKBootCam").AddComponent<Camera>();
        cam.clearFlags = CameraClearFlags.SolidColor;
        cam.backgroundColor = new Color(0.04f, 0.04f, 0.05f, 1f);
        cam.cullingMask = 0;
        DontDestroyOnLoad(cam.gameObject);
        HideSystemBars();
        stage = Stage.Hub;
    }

    // The companion normally hides the status bar and the gesture-navigation pill, but it does not
    // exist while the hub is up — without this the pill sits over the hub and then vanishes the
    // instant the game starts, which reads as a glitch. Done in C# against public Android APIs so
    // the hub owes nothing to the Java side (and Android restores the bars whenever the system file
    // picker takes and returns focus, hence OnApplicationFocus).
    const int UI_FLAG_HIDE = 4 | 2 | 256 | 512 | 1024 | 4096;   // FULLSCREEN|HIDE_NAV|LAYOUT_*|IMMERSIVE_STICKY
    const int BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE = 2;

    static void HideSystemBars()
    {
        try
        {
            using (var up = new AndroidJavaClass("com.unity3d.player.UnityPlayer"))
            using (var act = up.GetStatic<AndroidJavaObject>("currentActivity"))
                act.Call("runOnUiThread", new AndroidJavaRunnable(HideSystemBarsOnUiThread));
        }
        catch (Exception e) { Debug.Log($"HKBoot: hideBars dispatch failed {e.Message}"); }
    }

    static void HideSystemBarsOnUiThread()
    {
        try
        {
            using (var up = new AndroidJavaClass("com.unity3d.player.UnityPlayer"))
            using (var act = up.GetStatic<AndroidJavaObject>("currentActivity"))
            using (var win = act.Call<AndroidJavaObject>("getWindow"))
            using (var dv = win.Call<AndroidJavaObject>("getDecorView"))
            {
                dv.Call("setSystemUiVisibility", UI_FLAG_HIDE);
                try
                {
                    win.Call("setDecorFitsSystemWindows", false);
                    using (var c = win.Call<AndroidJavaObject>("getInsetsController"))
                    using (var t = new AndroidJavaClass("android.view.WindowInsets$Type"))
                    {
                        if (c != null)
                        {
                            c.Call("hide", t.CallStatic<int>("statusBars") | t.CallStatic<int>("navigationBars"));
                            c.Call("setSystemBarsBehavior", BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                        }
                    }
                }
                catch { }   // pre-API-30: the legacy flags above are the whole story
            }
        }
        catch (Exception e) { Debug.Log($"HKBoot: hideBars failed {e.Message}"); }
    }

    void OnApplicationFocus(bool focused)
    {
        if (focused && SetupActive) HideSystemBars();
    }

    string DescribeInstalledData()
    {
        try { return $"已安装，{new FileInfo(obbPath).Length / 1048576} MB"; }
        catch { return "已安装"; }
    }

    // Entering the game is now an explicit action, so the hub is reachable on every launch.
    //
    // If the data was built during THIS session the engine has already been past the point where it
    // mounts the OBB, so its contents are not addressable and loading the game would fail in a way
    // that looks like corruption. Relaunching is the only honest fix; the hub comes back with the
    // data green and one more tap starts it for real.
    public void StartGame()
    {
        if (!bootDataOk) { Debug.Log("HKBoot: data installed this session -> relaunching to mount it"); Restart(); return; }
        SetupActive = false;
        Debug.Log("HKBoot: starting game");
        HKDualScreen.EnsureStarted();
        UnityEngine.SceneManagement.SceneManager.LoadScene(1);   // HK defines its own global SceneManager — always qualify
        Destroy(gameObject);
    }

    static void ResolveObbPathStatic()
    {
        try
        {
            using (var up = new AndroidJavaClass("com.unity3d.player.UnityPlayer"))
            using (var act = up.GetStatic<AndroidJavaObject>("currentActivity"))
            using (var dir = act.Call<AndroidJavaObject>("getObbDir"))
            {
                bootObbDir = dir.Call<string>("getAbsolutePath");
                int vc = 1;
                try
                {
                    using (var pm = act.Call<AndroidJavaObject>("getPackageManager"))
                    using (var pi = pm.Call<AndroidJavaObject>("getPackageInfo", Application.identifier, 0))
                        vc = pi.Get<int>("versionCode");
                }
                catch { }
                bootObbPath = Path.Combine(bootObbDir, $"main.{vc}.{Application.identifier}.obb");
            }
        }
        catch (Exception e)
        {
            bootObbDir = Application.persistentDataPath;
            bootObbPath = Path.Combine(bootObbDir, $"main.1.{Application.identifier}.obb");
            Debug.Log($"HKBoot: obb dir lookup failed ({e.Message}), assuming {bootObbPath}");
        }
    }

    // Cheap validity gate. A full SHA-256 of ~790 MB costs seconds, so it runs once (after
    // provisioning) and the result is remembered; every later launch checks size + the marker.
    static bool ObbLooksValidStatic(out string why)
    {
        why = "";
        try
        {
            if (string.IsNullOrEmpty(bootObbPath) || !File.Exists(bootObbPath)) { why = "尚未安装游戏数据"; return false; }
            long len = new FileInfo(bootObbPath).Length;
            if (len < 64L * 1024 * 1024) { why = $"游戏数据似乎不完整（{len / 1048576} MB）"; return false; }
            if (EXPECTED_OBB_SIZE > 0 && len != EXPECTED_OBB_SIZE)
            { why = $"游戏数据为 {len / 1048576} MB，应为 {EXPECTED_OBB_SIZE / 1048576} MB"; return false; }
            // Pairing check. Unity black-screens on a GUID mismatch rather than failing usefully, so
            // catch it here and send the user back to setup with a message that says what is wrong.
            string apkGuid = "", obbGuid = "";
            try
            {
                using (var up = new AndroidJavaClass("com.unity3d.player.UnityPlayer"))
                using (var act = up.GetStatic<AndroidJavaObject>("currentActivity"))
                using (var pk = new AndroidJavaClass("com.radit.hkaux.HKPicker"))
                {
                    apkGuid = pk.CallStatic<string>("apkObbGuid", act);
                    obbGuid = pk.CallStatic<string>("obbGuid", bootObbPath);
                }
            }
            catch (Exception e) { Debug.Log($"HKBoot: guid check unavailable ({e.Message})"); }
            if (apkGuid.Length > 0 && obbGuid.Length > 0 && apkGuid != obbGuid)
            {
                Debug.Log($"HKBoot: OBB belongs to another build (apk {apkGuid} vs obb {obbGuid})");
                why = "已安装的游戏数据属于这个应用的另一个版本";
                return false;
            }

            // No stamp => this install did not put the data here (fresh install, or the user cleared
            // storage). Remove the orphan and start over, so the app is never in a state where the
            // data exists but nothing that describes or verifies it does.
            string want = StampFor(len);
            bool stamped = false;
            try { stamped = File.Exists(StampPath) && File.ReadAllText(StampPath).Trim() == want; } catch { }
            if (!stamped)
            {
                try { File.Delete(bootObbPath); } catch { }
                try { File.Delete(bootObbPath + ".part"); } catch { }
                why = "应用存储曾被清除，需要重新准备游戏数据";
                return false;
            }
            return true;
        }
        catch (Exception e) { why = "无法读取游戏数据（" + e.Message + "）"; return false; }
    }

    void EnsureStyles()
    {
        if (hStyle != null) return;
        var fg = new Color(0.93f, 0.92f, 0.88f);
        hStyle   = new GUIStyle(GUI.skin.label)  { fontSize = 42, fontStyle = FontStyle.Bold, wordWrap = true, richText = true };
        sStyle   = new GUIStyle(GUI.skin.label)  { fontSize = 24, wordWrap = true, richText = true };
        dimStyle = new GUIStyle(GUI.skin.label)  { fontSize = 20, wordWrap = true, richText = true };
        sepStyle = new GUIStyle(GUI.skin.label)  { fontSize = 18, fontStyle = FontStyle.Bold };
        // Rows are left-aligned two-liners: the whole row is the touch target, because this is a
        // handheld and a 24 px hit box next to a label is not something you can reliably hit.
        bStyle   = new GUIStyle(GUI.skin.button) { fontSize = 25, wordWrap = true, richText = true,
                                                  alignment = TextAnchor.MiddleLeft,
                                                  padding = new RectOffset(20, 20, 12, 12) };
        okStyle  = new GUIStyle(GUI.skin.button) { fontSize = 28, fontStyle = FontStyle.Bold, richText = true,
                                                  alignment = TextAnchor.MiddleCenter };
        hStyle.normal.textColor = sStyle.normal.textColor = fg;
        dimStyle.normal.textColor = new Color(0.60f, 0.60f, 0.58f);
        sepStyle.normal.textColor = new Color(0.52f, 0.52f, 0.50f);
        // Unity's built-in IMGUI font has no CJK glyphs. Use a system-provided
        // dynamic font for every launcher style (the game data stays untouched).
        try
        {
            Font cjk = null;
            string[] wanted = { "Noto Sans CJK SC", "Noto Sans SC", "Source Han Sans SC", "Droid Sans Fallback" };
            string[] installed = Font.GetOSInstalledFontNames();
            foreach (string name in wanted)
            {
                if (Array.IndexOf(installed, name) >= 0)
                {
                    cjk = Font.CreateDynamicFontFromOSFont(name, 32);
                    if (cjk != null) break;
                }
            }
            if (cjk == null)
                cjk = Font.CreateDynamicFontFromOSFont(new string[] { "Noto Sans CJK SC", "Noto Sans SC", "Droid Sans Fallback", "sans-serif" }, 32);
            if (cjk != null)
                hStyle.font = sStyle.font = dimStyle.font = sepStyle.font = bStyle.font = okStyle.font = cjk;
            else Debug.LogWarning("HKBoot: no CJK font found; Chinese labels may show boxes.");
        }
        catch (Exception e) { Debug.LogWarning("HKBoot: CJK font setup failed: " + e.Message); }
    }

    const string GREEN = "#79c479", AMBER = "#d8b25a", RED = "#e07a5f";

    static string Tick(bool done)
    {
        return done ? $"<color={GREEN}><b>[x]</b></color>  " : "<color=#7a7a78><b>[  ]</b></color>  ";
    }

    void Separator()
    {
        GUILayout.Space(16);
        var line = GUILayoutUtility.GetRect(1f, 2f, GUILayout.ExpandWidth(true));
        var was = GUI.color;
        GUI.color = new Color(1f, 1f, 1f, 0.16f);
        GUI.DrawTexture(line, Texture2D.whiteTexture);
        GUI.color = was;
        GUILayout.Space(14);
    }

    // A step the user can complete in any order, showing whether it is done and what was chosen.
    bool StepButton(bool done, string title, string sub)
    {
        return GUILayout.Button($"{Tick(done)}{title}\n<color=#8d8d8a><size=19>          {sub}</size></color>",
                                bStyle, GUILayout.Height(96));
    }

    void OnGUI()
    {
        if (!SetupActive) return;
        EnsureStyles();
        float w = Mathf.Min(Screen.width * 0.88f, 1000f), h = Screen.height * 0.94f;
        GUILayout.BeginArea(new Rect((Screen.width - w) * 0.5f, (Screen.height - h) * 0.5f, w, h));

        if (stage == Stage.Busy)        DrawBusy(w);
        else if (stage == Stage.Failed) DrawFailed();
        else if (page == Page.Import)   DrawImport();
        else if (page == Page.Saves)    DrawSaves();
        else if (page == Page.Mods)     DrawMods();
        else                            DrawMenu();

        GUILayout.EndArea();
    }

    void Header(string sub, string subColor)
    {
        GUILayout.Label("HK: Dual Souls", hStyle);
        if (sub.Length > 0) GUILayout.Label($"<color={subColor}>{sub}</color>", sStyle);
        GUILayout.Space(14);
    }

    // ---- the three top-level destinations -----------------------------------------------------
    void DrawMenu()
    {
        Header(HasGameData ? $"游戏数据：{dataStatus}" : dataStatus, HasGameData ? GREEN : AMBER);

        // Start game is HIDDEN, not greyed: with no game data it is not a thing you can do yet, and a
        // dead button on the first screen just invites tapping it.
        if (HasGameData)
        {
            if (GUILayout.Button("开始游戏", okStyle, GUILayout.Height(104))) StartGame();
            if (!bootDataOk) GUILayout.Label("应用会重新加载一次，以挂载新准备好的游戏数据。", dimStyle);
            GUILayout.Space(18);
        }

        // Tweaks visibility checkbox (DEFAULT OFF). Placed HIGH and drawn bright in BOTH states —
        // the original grey "[  ]" row under Save Files read as a disabled button on the device
        // and the user could not find/select it. Same style as the other menu buttons.
        // [HARDWARE] Dual screen as a launcher toggle, so it can be set BEFORE the game starts — same shape
        // as the Mod menu row below. On a single-screen device it is shown but inert, which explains the
        // port's premise instead of silently hiding it. Replaces the status line that used to sit at the
        // bottom of the hub, where it clipped [user: "its cropped"].
        bool dsHw = HKGameOptions.SecondScreenPresent;
        bool dsOn = dsHw && HKGameOptions.Value == 1;
        string dsTick = dsOn ? $"<color={GREEN}><b>[x]</b></color>" : "<color=#ffffff><b>[  ]</b></color>";
        string dsState = dsHw ? (dsOn ? "已开启" : "已关闭，点按开启") : "不可用";
        string dsWhy = dsHw ? "下屏显示 HUD、地图和物品栏；关闭则全部显示在主屏"
                            : "未检测到此设备的第二块屏幕";
        if (GUILayout.Button($"{dsTick}  双屏显示 — {dsState}\n<color=#b8b8b4><size=19>          {dsWhy}</size></color>",
                             okStyle, GUILayout.Height(88)) && dsHw)
            HKGameOptions.SetValue(dsOn ? 0 : 1);
        GUILayout.Space(12);

        bool twv = HKTweaks.MenuVisible;
        string twTick = twv ? $"<color={GREEN}><b>[x]</b></color>" : "<color=#ffffff><b>[  ]</b></color>";
        if (GUILayout.Button($"{twTick}  Mod 菜单 — {(twv ? "已开启" : "已关闭，点按开启")}\n<color=#b8b8b4><size=19>          开关在下屏帧率读数旁；关闭则保持完全原版</size></color>",
                             okStyle, GUILayout.Height(88)))
            HKTweaks.SetMenuVisible(!twv);
        GUILayout.Space(12);

        if (GUILayout.Button("导入游戏", okStyle, GUILayout.Height(88))) page = Page.Import;
        GUILayout.Space(12);
        if (GUILayout.Button("皮肤与 Mod", okStyle, GUILayout.Height(88))) page = Page.Mods;
        GUILayout.Space(12);
        if (GUILayout.Button("存档管理", okStyle, GUILayout.Height(88))) page = Page.Saves;
        GUILayout.Space(12);
        DrawUpdateRow(okStyle, dimStyle);

        if (!HasGameData)
        {
            GUILayout.Space(20);
            GUILayout.Label("打开 <b>导入游戏</b>，用你自己拥有的《空洞骑士》副本准备游戏数据。"
                          + "完成之前还没有可以启动的内容。", dimStyle);
        }
    }

    bool BackRow()
    {
        bool back = GUILayout.Button("<  返回", bStyle, GUILayout.Height(60), GUILayout.Width(200f));
        GUILayout.Space(10);
        return back;
    }

    void DrawImport()
    {
        if (BackRow()) { page = Page.Menu; return; }
        Header(HasGameData ? $"游戏数据：{dataStatus}" : dataStatus, HasGameData ? GREEN : AMBER);

        // The one thing a first-time user most needs to know, before any button.
        GUILayout.Label("本应用不附带游戏数据。它会用你自己拥有的《空洞骑士》副本来生成所需数据，"
                      + "有<b>两种方式</b>：", sStyle);
        GUILayout.Space(8);
        GUILayout.Label("<b>1.  游戏文件夹 + 补丁</b>   —   由应用在本机重新生成数据。\n"
                      + "<b>2.  已生成的 .obb</b>   —   在 PC 或 Termux 上制作后直接复制进来。\n\n"
                      + "两种方式任选其一，不需要同时准备。", dimStyle);
        Separator();

        scroll = GUILayout.BeginScrollView(scroll);
        GUILayout.Label("方式一 — 在本机用自己的游戏副本生成", sepStyle);
        if (HasGameData) GUILayout.Label("已经完成 — 只有需要重新生成时才要再选择。", dimStyle);
        GUILayout.Space(8);

        if (StepButton(HasFolder, "《空洞骑士》游戏文件夹",
                       HasFolder ? PlayerPrefs.GetString(PP_SRC_INFO, "已选择")
                                 : "尚未选择  —  点按选择"))
            HKProvision.PickGameFolder(this);
        GUILayout.Space(8);

        if (StepButton(HasPatch, $"补丁文件（{HKManifest.PatchName}）",
                       HasPatch ? PlayerPrefs.GetString(PP_PATCH_INFO, "已选择")
                                : "尚未选择  —  点按选择"))
            HKProvision.PickPatch(this);
        GUILayout.Space(12);

        bool ready = HasFolder && HasPatch;
        GUI.enabled = ready;
        if (GUILayout.Button(ready ? "生成游戏数据" : "生成游戏数据（请先选择上面两项）",
                             okStyle, GUILayout.Height(76)))
            HKProvision.BuildData(this);
        GUI.enabled = true;

        Separator();
        GUILayout.Label("方式二 — 安装已生成的 .OBB", sepStyle);
        GUILayout.Label("无需打补丁：文件会直接复制到安装位置。", dimStyle);
        GUILayout.Space(8);
        if (GUILayout.Button("        选择 .obb 文件", bStyle, GUILayout.Height(72)))
            HKProvision.PickExistingObb(this);
        GUILayout.EndScrollView();
    }

    // [UPDATE] Release check, in the shape Dusklight uses: checked once in the background when the hub
    // opens, and an update offers the release PAGE rather than installing itself. Android does not allow an
    // app to replace itself without the user confirming, and pulling ~900 MB unasked would be rude.
    void DrawUpdateRow(GUIStyle okStyle, GUIStyle dimStyle)
    {
        switch (HKUpdate.Status)
        {
            case HKUpdate.State.Available:
                if (GUILayout.Button($"发现更新 — <b>{HKUpdate.LatestTag}</b>\n"
                                   + $"<color=#b8b8b4><size=19>          当前版本 {Application.version}；点按打开发布页</size></color>",
                                     okStyle, GUILayout.Height(88)))
                    HKUpdate.OpenReleasePage();
                break;

            case HKUpdate.State.Checking:
                GUILayout.Label("<color=#b8b8b4>正在检查更新…</color>", dimStyle);
                break;

            default:   // UpToDate / Failed / Idle — quiet, with a manual re-check
                GUILayout.BeginHorizontal();
                GUILayout.Label($"<color=#8d8d8a>{(string.IsNullOrEmpty(HKUpdate.Message) ? "版本 " + Application.version : HKUpdate.Message)}</color>", dimStyle);
                if (GUILayout.Button("检查更新", okStyle, GUILayout.Height(52), GUILayout.Width(180f)))
                    HKUpdate.Begin(this, true);
                GUILayout.EndHorizontal();
                break;
        }
    }

    void DrawSaves()
    {
        if (BackRow()) { page = Page.Menu; return; }
        GUILayout.Label("存档管理", hStyle);
        GUILayout.Label("《空洞骑士》有四个存档位。导出会把存档复制到你选择的文件夹；"
                      + "导入会用你选择的存档文件覆盖对应存档位。", dimStyle);
        GUILayout.Label("存档保护已启用：如果游戏写入了 userN.dat.new 却未能替换正式存档，"
                      + "下次启动时会先备份原档，再自动恢复最新的存档。", dimStyle);
        GUILayout.Space(14);

        scroll = GUILayout.BeginScrollView(scroll);
        for (int n = 1; n <= HKSaves.SLOTS; n++)
        {
            bool exists = HKSaves.Exists(n);
            GUILayout.Label($"{Tick(exists)}<b>存档位 {n}</b>   <color=#8d8d8a><size=20>{HKSaves.Describe(n)}</size></color>", sStyle);
            GUILayout.BeginHorizontal();
            GUI.enabled = exists;                                  // nothing to export from an empty slot
            if (GUILayout.Button("导出", bStyle, GUILayout.Height(62), GUILayout.Width(190f))) HKSaves.Export(this, n);
            GUI.enabled = true;
            if (GUILayout.Button("导入", bStyle, GUILayout.Height(62), GUILayout.Width(190f))) HKSaves.Import(this, n);
            GUILayout.EndHorizontal();
            GUILayout.Space(14);
        }
        GUILayout.Label("导入会直接覆盖所选的存档位；覆盖前的原档会保留为 .hkbak，选错时可以找回。"
                      + "恢复自动存档前，原档和 .new 会另外备份到 hkrecovery 文件夹。", dimStyle);
        GUILayout.EndScrollView();
    }

    // ---- Mods (asset mods / Custom Knight-format skins; see the mods-feasibility notes (kept outside this repo)) ----
    void DrawMods()
    {
        if (BackRow()) { page = Page.Menu; return; }
        GUILayout.Label("皮肤与 Mod", hStyle);
        GUILayout.Label("仅支持资源替换：这里的 Mod 是一个装有 PNG 图集的文件夹，图片文件名必须与游戏的"
                      + "精灵图名称一致（Custom Knight 皮肤格式：<b>Knight.png</b>、<b>Sprint.png</b> 等）。"
                      + "它们只会在游戏中生效，可随时开关，不会修改游戏数据。"
                      + "依赖 Modding API 的代码型 Mod（如随机化等）无法在此版本运行。", dimStyle);
        GUILayout.Space(12);
        if (GUILayout.Button("        导入 Mod（选择其文件夹）", bStyle, GUILayout.Height(72)))
            HKMods.ImportFolder(this);
        GUILayout.Space(10);

        scroll = GUILayout.BeginScrollView(scroll);
        var mods = HKMods.List();
        if (mods.Count == 0)
            GUILayout.Label("尚未安装 Mod。", dimStyle);
        foreach (var m in mods)
        {
            bool on = m.enabled == 1;
            GUILayout.Label($"{Tick(on)}<b>{m.name}</b>   <color=#8d8d8a><size=20>{m.sheets} 张图集，"
                          + $"{HKMods.ModBytes(m.id) / 1048576} MB{(on ? "" : "  —  已停用")}</size></color>", sStyle);
            GUILayout.BeginHorizontal();
            if (GUILayout.Button(on ? "停用" : "启用", bStyle, GUILayout.Height(62), GUILayout.Width(220f)))
                HKMods.SetEnabled(m.id, !on);
            if (GUILayout.Button("删除", bStyle, GUILayout.Height(62), GUILayout.Width(190f)))
                HKMods.Delete(m.id);
            GUILayout.EndHorizontal();
            GUILayout.Space(12);
        }
        GUILayout.Space(6);
        GUILayout.Label("图集启用时会以未压缩图像载入（每张 2048px 图集约占用 16 MB 内存）。"
                      + "多个 Mod 替换同一张图集时，列表中靠下的生效。", dimStyle);
        GUILayout.EndScrollView();
    }

    // ---- transient states ---------------------------------------------------------------------
    void DrawBusy(float w)
    {
        GUILayout.Label("HK: Dual Souls", hStyle);
        GUILayout.Space(10);
        GUILayout.Label(detail, sStyle);
        GUILayout.Space(14);

        // The bar previously drew its fill with the SAME GUI.Box style as its track, i.e. grey over
        // grey — so it could never look like it was moving no matter how good the numbers were.
        // Draw both explicitly instead, and only show a bar when there is a real fraction to show.
        if (!cancellable)
        {
            var bar = GUILayoutUtility.GetRect(w - 40f, 30f);
            var was = GUI.color;
            GUI.color = new Color(1f, 1f, 1f, 0.14f);
            GUI.DrawTexture(bar, Texture2D.whiteTexture);
            GUI.color = new Color(0.47f, 0.77f, 0.47f, 1f);
            GUI.DrawTexture(new Rect(bar.x, bar.y, bar.width * Mathf.Clamp01(progress), bar.height), Texture2D.whiteTexture);
            GUI.color = was;
            GUILayout.Space(8);
            GUILayout.Label($"{Mathf.RoundToInt(Mathf.Clamp01(progress) * 100f)}%", sStyle);
        }

        GUILayout.Space(18);
        GUILayout.Label(cancellable ? "正在等待系统文件选择器…"
                                    : "请保持应用开启 — 这可能需要几分钟。", dimStyle);
        if (cancellable)
        {
            GUILayout.Space(16);
            if (GUILayout.Button("返回", okStyle, GUILayout.Height(64))) stage = Stage.Hub;
        }
    }

    void DrawFailed()
    {
        GUILayout.Label($"<color={RED}>操作没有成功</color>", hStyle);
        GUILayout.Space(6);
        GUILayout.Label(error, sStyle);
        GUILayout.Space(22);
        if (GUILayout.Button("返回", okStyle, GUILayout.Height(72))) { error = ""; stage = Stage.Hub; }
    }

    // ---- callbacks from HKProvision / HKSaves ---------------------------------------------------
    public void OnCancelled()                 { stage = Stage.Hub; }
    public void OnFailed(string msg)          { error = msg; stage = Stage.Failed; }
    public void OnPicking(string what)        { detail = what; progress = 0f; cancellable = true;  stage = Stage.Busy; }
    public void OnProgress(string s, float p) { detail = s; progress = p;     cancellable = false; stage = Stage.Busy; }
    public void OnDone(string msg)            { detail = msg; stage = Stage.Hub; }

    public void OnFolderReady(string uri, string prefix, string info)
    {
        PlayerPrefs.SetString(PP_SRC_URI, uri);
        PlayerPrefs.SetString(PP_SRC_PREFIX, prefix);
        PlayerPrefs.SetString(PP_SRC_INFO, info);
        PlayerPrefs.Save();
        stage = Stage.Hub;
    }

    public void OnPatchReady(string uri, string info)
    {
        PlayerPrefs.SetString(PP_PATCH_URI, uri);
        PlayerPrefs.SetString(PP_PATCH_INFO, info);
        PlayerPrefs.Save();
        stage = Stage.Hub;
    }

    // A stored pick can go stale (the file was moved, or the SAF grant was revoked). Drop the tick
    // so the hub shows the truth rather than a checkmark that no longer opens anything.
    public void ForgetFolder() { PlayerPrefs.DeleteKey(PP_SRC_URI); PlayerPrefs.DeleteKey(PP_SRC_INFO); PlayerPrefs.Save(); }
    public void ForgetPatch()  { PlayerPrefs.DeleteKey(PP_PATCH_URI); PlayerPrefs.DeleteKey(PP_PATCH_INFO); PlayerPrefs.Save(); }

    public void OnInstalled()
    {
        HasGameData = true;
        dataStatus = DescribeInstalledData();
        page = Page.Menu;          // the job is done — put START GAME in front of the user
        stage = Stage.Hub;
    }

    public string ObbPath => obbPath;
    public string ObbDir  => obbDir;

    public void Restart()
    {
        try
        {
            using (var up = new AndroidJavaClass("com.unity3d.player.UnityPlayer"))
            using (var act = up.GetStatic<AndroidJavaObject>("currentActivity"))
            using (var picker = new AndroidJavaClass("com.radit.hkaux.HKPicker"))
                picker.CallStatic("restartApp", act);
        }
        catch (Exception e) { Debug.Log($"HKBoot: restart failed {e.Message}"); Application.Quit(); }
    }
}
