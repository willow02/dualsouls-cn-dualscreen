using System;
using System.Collections;
using System.IO;
using UnityEngine;

// [SAVES] Export/import of Hollow Knight's four save slots, driven from the hub's "Save Files" screen.
//
// HK keeps its saves next to everything else in persistentDataPath: userN.dat, plus a version-suffixed
// userN_<gameVersion>.dat, plus its own .bak1/.bak2 rotations and a global shared.dat. We only move the
// two files that ARE the slot — the rotations are HK's business and copying them back would just fight
// its own bookkeeping.
//
// Why this file exists at all: the app's data directory is wiped by "Clear storage" and disappears with
// the package, and there is no other copy of a save anywhere. Both directions go through the Storage
// Access Framework, so the user picks the location and no storage permission is needed.
//
// Export is written entirely against public Android APIs from C# (DocumentsContract + ContentResolver)
// rather than adding a Java helper — deliberately, because touching HKPicker.java would force a FULL
// Unity build, which regenerates the OBB with a new unity_obb_guid and would invalidate the released
// patch and every existing install's game data. Import reuses the existing threaded copy helper.
public static class HKSaves
{
    public const int SLOTS = 4;
    const long MIN_SAVE_BYTES = 256;
    const long MAX_SAVE_BYTES = 8L * 1024 * 1024;
    // The game writes userN.dat.new before replacing userN.dat. On some Android
    // storage providers that replacement fails and the old userN.dat is loaded.
    // Count from the most recent startup/export/import check, for the hub UI.
    public static int LastRecoveredCount = 0;

    static string Dir { get { return Application.persistentDataPath; } }
    public static string SlotPath(int n)      { return Path.Combine(Dir, $"user{n}.dat"); }
    public static string SlotVersioned(int n) { return Path.Combine(Dir, $"user{n}_{HKManifest.GameVersion}.dat"); }
    public static string PendingPath(int n) { return SlotPath(n) + ".new"; }
    static string RecoveryRoot { get { return Path.Combine(Dir, "hkrecovery"); } }

    public static bool Exists(int n)
    {
        try { return File.Exists(SlotPath(n)); } catch { return false; }
    }

    public static string Describe(int n)
    {
        try
        {
            if (!Exists(n)) return "空";
            var fi = new FileInfo(SlotPath(n));
            return $"{fi.Length / 1024} KB   ·   {fi.LastWriteTime:MM-dd HH:mm}";
        }
        catch { return "无法读取"; }
    }

    public static void Export(HKBoot ui, int n) { ui.StartCoroutine(ExportFlow(ui, n)); }
    public static void Import(HKBoot ui, int n) { ui.StartCoroutine(ImportFlow(ui, n)); }

    // ---- recovery of a save that the game wrote but could not publish -------------------------
    // Pure managed fallback: HK's own save writer is inside the game, so this does not
    // alter its File.Replace call. It does ensure a completed .new file is not lost or
    // silently rolled back the next time the launcher starts.
    // Safety rules: only slots 1..4; plausible size; only if newer than the primary;
    // archive every existing copy BEFORE touching the primary; never delete the only
    // copy of the pending save. Returns the number of slots recovered.
    public static int RecoverPendingSaves()
    {
        LastRecoveredCount = 0;
        if (!Directory.Exists(Dir)) return 0;
        for (int n = 1; n <= SLOTS; n++)
        {
            string primary = SlotPath(n), pending = PendingPath(n);
            try
            {
                if (!File.Exists(pending)) continue;
                long pendingLen = new FileInfo(pending).Length;
                if (pendingLen < MIN_SAVE_BYTES || pendingLen > MAX_SAVE_BYTES)
                {
                    Debug.LogWarning($"HKSaves: slot {n}: pending save has implausible size {pendingLen}; left untouched.");
                    continue;
                }
                bool hasPrimary = File.Exists(primary);
                DateTime pendingTime = File.GetLastWriteTimeUtc(pending);
                if (hasPrimary && pendingTime < File.GetLastWriteTimeUtc(primary))
                {
                    // Usually an old leftover after a later import/manual restore. Do not
                    // let it overwrite the newer primary; keep it for manual inspection.
                    Debug.LogWarning($"HKSaves: slot {n}: .new is older than user{n}.dat; not promoting it.");
                    continue;
                }

                string archiveBase = Path.Combine(RecoveryRoot, DateTime.Now.ToString("yyyyMMdd-HHmmss-fff") + $"-slot{n}");
                string archive = archiveBase;
                for (int suffix = 2; Directory.Exists(archive); suffix++)
                    archive = archiveBase + "-" + suffix;
                Directory.CreateDirectory(archive);
                if (hasPrimary)
                {
                    string oldCopy = Path.Combine(archive, $"user{n}.dat");
                    File.Copy(primary, oldCopy, false);
                    if (new FileInfo(oldCopy).Length != new FileInfo(primary).Length)
                        throw new IOException("backup length mismatch");
                }
                string pendingCopy = Path.Combine(archive, $"user{n}.dat.new");
                File.Copy(pending, pendingCopy, false);
                if (new FileInfo(pendingCopy).Length != pendingLen)
                    throw new IOException("pending backup length mismatch");
                string twin = SlotVersioned(n);
                if (File.Exists(twin))
                    File.Copy(twin, Path.Combine(archive, Path.GetFileName(twin)), false);

                // Publish both files the game reads. The archive above is the rollback.
                File.Copy(pending, primary, true);
                File.Copy(pending, twin, true);
                DateTime newer = pendingTime > DateTime.UtcNow ? pendingTime.AddSeconds(1) : DateTime.UtcNow;
                File.SetLastWriteTimeUtc(primary, newer);
                File.SetLastWriteTimeUtc(twin, newer);
                try { File.Delete(pending); }
                catch (Exception e) { Debug.LogWarning($"HKSaves: slot {n}: recovered, but could not retire .new ({e.Message})"); }
                LastRecoveredCount++;
                Debug.Log($"HKSaves: recovered slot {n} from {pendingLen} byte .new; originals archived in {archive}");
            }
            catch (Exception e)
            {
                // Leave both originals alone on failure. The archive, if already made,
                // remains available for a manual restore.
                Debug.LogError($"HKSaves: could not recover slot {n}: {e}");
            }
        }
        return LastRecoveredCount;
    }

    // ---- export ---------------------------------------------------------------------------------
    static IEnumerator ExportFlow(HKBoot ui, int n)
    {
        RecoverPendingSaves();
        if (!HKProvision.Ready()) { ui.OnFailed("无法连接 Android 文件接口。"); yield break; }
        if (!Exists(n)) { ui.OnFailed($"存档位 {n} 为空，没有可导出的存档。"); yield break; }

        string res = Path.Combine(Dir, HKProvision.PICK_FOLDER_RESULT);
        ui.OnPicking($"请选择存档位 {n} 的导出文件夹…");
        yield return null;
        try { HKProvision.Picker.CallStatic("pick", HKProvision.Activity, Dir); }
        catch (Exception e) { ui.OnFailed("无法打开文件夹选择器：" + e.Message); yield break; }

        string tree = null;
        yield return HKProvision.WaitForPick(res, r => tree = r);
        if (tree == null) { ui.OnFailed("文件夹选择器等待超时。"); yield break; }
        if (tree.Length == 0) { ui.OnCancelled(); yield break; }

        ui.OnProgress($"正在导出存档位 {n}…", 0f);
        yield return null;

        // ONE file per slot. HK keeps a version-suffixed twin next to userN.dat, but Import writes that
        // twin itself from whatever is picked, so exporting both would just hand the user two identical
        // files and an invitation to pick the wrong one.
        string err = null, where = null;
        if (!WriteIntoTree(tree, Path.GetFileName(SlotPath(n)), SlotPath(n), out err, out where))
        { ui.OnFailed($"导出失败：\n{err}"); yield break; }
        Debug.Log($"HKSaves: exported slot {n} -> {where}");
        // Name the destination: an export that only says "done" cannot be checked, and SAF puts the
        // file wherever the picker was pointed, which is not always where the user thought it was.
        ui.OnDone($"存档位 {n} 已导出为 user{n}.dat\n\n位置：{where}");
    }

    // Create a document inside a picked SAF tree and stream a local file into it.
    static bool WriteIntoTree(string treeUriStr, string displayName, string srcPath, out string err, out string where)
    {
        err = null; where = null;
        try
        {
            // Java's byte is SIGNED, so a Java byte[] parameter is sbyte[] on this side. Passing byte[]
            // makes Unity convert it and log "converting Byte array is obsolete" on every call; the
            // reinterpret below is the type the JNI call actually wants.
            byte[] raw = File.ReadAllBytes(srcPath);            // saves are ~64 KB; one read is fine
            var bytes = new sbyte[raw.Length];
            Buffer.BlockCopy(raw, 0, bytes, 0, raw.Length);
            using (var uriCls = new AndroidJavaClass("android.net.Uri"))
            using (var dc = new AndroidJavaClass("android.provider.DocumentsContract"))
            using (var resolver = HKProvision.Activity.Call<AndroidJavaObject>("getContentResolver"))
            using (var treeUri = uriCls.CallStatic<AndroidJavaObject>("parse", treeUriStr))
            {
                string treeDocId = dc.CallStatic<string>("getTreeDocumentId", treeUri);
                where = treeDocId;                              // e.g. "primary:Download/HK saves"
                using (var parent = dc.CallStatic<AndroidJavaObject>("buildDocumentUriUsingTree", treeUri, treeDocId))
                using (var doc = dc.CallStatic<AndroidJavaObject>("createDocument", resolver, parent,
                                                                 "application/octet-stream", displayName))
                {
                    if (doc == null) { err = $"该文件夹无法创建名为 {displayName} 的文件"; return false; }
                    where = $"{treeDocId}  ({doc.Call<string>("toString")})";
                    using (var os = resolver.Call<AndroidJavaObject>("openOutputStream", doc))
                    {
                        if (os == null) { err = "无法打开目标文件写入"; return false; }
                        os.Call("write", bytes);
                        os.Call("flush");
                        os.Call("close");
                    }
                }
            }
            return true;
        }
        catch (Exception e) { err = e.Message; return false; }
    }

    // ---- import ---------------------------------------------------------------------------------
    static IEnumerator ImportFlow(HKBoot ui, int n)
    {
        RecoverPendingSaves();
        if (!HKProvision.Ready()) { ui.OnFailed("无法连接 Android 文件接口。"); yield break; }

        string res = Path.Combine(Dir, HKProvision.PICK_FILE_RESULT);
        ui.OnPicking($"请选择要导入存档位 {n} 的存档文件…");
        yield return null;
        try { HKProvision.Picker.CallStatic("pickFile", HKProvision.Activity, Dir); }
        catch (Exception e) { ui.OnFailed("无法打开文件选择器：" + e.Message); yield break; }

        string uri = null;
        yield return HKProvision.WaitForPick(res, r => uri = r);
        if (uri == null) { ui.OnFailed("文件选择器等待超时。"); yield break; }
        if (uri.Length == 0) { ui.OnCancelled(); yield break; }

        // Size sanity: a slot is tens of KB. Catching "you picked the 667 MB patch" here is much kinder
        // than overwriting a save with it and finding out when the game refuses to load.
        long sz = -1;
        try { sz = HKProvision.Picker.CallStatic<long>("uriSize", HKProvision.Activity, uri); } catch { }
        if (sz == 0) { ui.OnFailed("所选文件为空。"); yield break; }
        if (sz > MAX_SAVE_BYTES)
        { ui.OnFailed($"所选文件为 {sz / 1048576} MB，而《空洞骑士》存档通常只有数十 KB。这不是有效的存档文件。"); yield break; }

        // Keep whatever is being replaced. An import is destructive and the thing it destroys may be
        // the only copy, so the undo has to exist before the write, not after.
        try
        {
            if (File.Exists(SlotPath(n))) File.Copy(SlotPath(n), SlotPath(n) + ".hkbak", true);
        }
        catch (Exception e) { Debug.Log($"HKSaves: could not back up slot {n} ({e.Message})"); }

        ui.OnProgress($"正在导入存档位 {n}…", 0f);
        try { HKProvision.Picker.CallStatic("installFile", HKProvision.Activity, uri, SlotPath(n)); }
        catch (Exception e) { ui.OnFailed("无法开始复制：" + e.Message); yield break; }

        while (true)
        {
            bool done = false; long cd = 0, ct = 0;
            try
            {
                done = HKProvision.Picker.CallStatic<bool>("isCopyFinished");
                cd = HKProvision.Picker.CallStatic<long>("getCopyDone");
                ct = HKProvision.Picker.CallStatic<long>("getCopyTotal");
            }
            catch { }
            ui.OnProgress($"正在导入存档位 {n}…", ct > 0 ? (float)cd / ct : 0f);
            if (done) break;
            yield return new WaitForSecondsRealtime(0.15f);
        }

        string cerr = "";
        try { cerr = HKProvision.Picker.CallStatic<string>("getCopyError"); } catch { }
        if (!string.IsNullOrEmpty(cerr)) { ui.OnFailed("导入失败：" + cerr); yield break; }

        // HK looks for the version-suffixed twin on this build, so write both or the slot reads as the
        // OLD save (or as empty) even though userN.dat is sitting right there. A failed twin write is a
        // FAILED import (the game would load the old save while the UI claims success) — surface it.
        try { File.Copy(SlotPath(n), SlotVersioned(n), true); }
        catch (Exception e)
        {
            ui.OnFailed($"导入已复制文件，但未能激活存档（{e.Message}）。\n\n请重试；原存档保留为 user{n}.dat.hkbak。");
            yield break;
        }

        // An import deliberately replaces this slot; do not let an older failed
        // game write be promoted over it on the next launch.
        try { if (File.Exists(PendingPath(n))) File.Delete(PendingPath(n)); } catch { }
        Debug.Log($"HKSaves: imported slot {n} ({sz} bytes)");
        ui.OnDone($"存档位 {n} 已导入，重启游戏后生效。\n\n原存档保留为 user{n}.dat.hkbak。");
    }
}
