using System;
using System.IO;
using System.Linq;
using UnityEngine;

static class Program
{
    static int passed, failed;
    static readonly string Old = "OLD SAVE - original\n" + new string('O', 1023);
    static readonly string Fresh = "NEW SAVE - written by the game to .new\n" + new string('N', 2047);

    static void Check(bool condition, string name)
    {
        if (condition) { passed++; Console.WriteLine("PASS " + name); }
        else { failed++; Console.WriteLine("FAIL " + name); }
    }

    static void Put(string path, string s) { File.WriteAllText(path, s); }
    static string Read(string path) { return File.ReadAllText(path); }
    static void Age(string path, TimeSpan ago) { File.SetLastWriteTimeUtc(path, DateTime.UtcNow - ago); }
    static string OneArchive() { return Directory.GetDirectories(Path.Combine(Application.persistentDataPath, "hkrecovery")).Single(); }
    static string Twin(int n) { return Path.Combine(Application.persistentDataPath, $"user{n}_{HKManifest.GameVersion}.dat"); }
    static string Primary(int n) { return Path.Combine(Application.persistentDataPath, $"user{n}.dat"); }
    static string Pending(int n) { return Primary(n) + ".new"; }

    static void Main()
    {
        string root = Path.Combine(Path.GetTempPath(), "hksaves-recovery-tests-" + Guid.NewGuid().ToString("N"));
        try
        {
            Directory.CreateDirectory(root);
            Application.persistentDataPath = root;

            // 1. The reported situation: game wrote a newer .new, old primary/twin remain.
            Put(Primary(1), Old); Put(Twin(1), Old); Age(Primary(1), TimeSpan.FromMinutes(5)); Put(Pending(1), Fresh);
            Check(HKSaves.RecoverPendingSaves() == 1, "newer pending save is recovered");
            Check(Read(Primary(1)) == Fresh && Read(Twin(1)) == Fresh, "primary and versioned twin both updated");
            Check(!File.Exists(Pending(1)), "retired pending file is deleted");
            string a1 = OneArchive();
            Check(Read(Path.Combine(a1, "user1.dat")) == Old, "old primary archived");
            Check(Read(Path.Combine(a1, "user1.dat.new")) == Fresh, "recovered pending copy archived");
            Check(File.GetLastWriteTimeUtc(Primary(1)) > File.GetLastWriteTimeUtc(Twin(1)) ||
                  File.GetLastWriteTimeUtc(Primary(1)) == File.GetLastWriteTimeUtc(Twin(1)), "primary timestamp not older than twin");
            Check(HKSaves.RecoverPendingSaves() == 0 && Read(Primary(1)) == Fresh, "recovery is idempotent");

            // 2. Old leftover must never roll back a newer good save.
            Put(Primary(2), Old); Put(Twin(2), Old); Put(Pending(2), Fresh); Age(Pending(2), TimeSpan.FromHours(1));
            Check(HKSaves.RecoverPendingSaves() == 0, "older pending save rejected");
            Check(Read(Primary(2)) == Old && Read(Twin(2)) == Old && File.Exists(Pending(2)), "older pending leaves all files intact");

            // 3. First save: no primary yet, only .new.
            Put(Pending(3), Fresh);
            Check(HKSaves.RecoverPendingSaves() == 1, "first save with no primary recovered");
            Check(Read(Primary(3)) == Fresh && Read(Twin(3)) == Fresh, "first save published to both names");
            string a3 = Directory.GetDirectories(Path.Combine(root, "hkrecovery")).Single(d => d.Contains("-slot3"));
            Check(File.Exists(Path.Combine(a3, "user3.dat.new")) && !File.Exists(Path.Combine(a3, "user3.dat")), "first-save archive contains pending only");

            // 4. Empty / implausible pending files are not promoted.
            Put(Primary(4), Old); Put(Twin(4), Old); Put(Pending(4), "");
            Check(HKSaves.RecoverPendingSaves() == 0 && Read(Primary(4)) == Old && File.Exists(Pending(4)), "empty pending rejected");
            Put(Pending(4), "truncated");
            Check(HKSaves.RecoverPendingSaves() == 0 && Read(Primary(4)) == Old && File.Exists(Pending(4)), "implausibly small pending rejected");
            File.WriteAllBytes(Pending(4), new byte[8 * 1024 * 1024 + 1]);
            Check(HKSaves.RecoverPendingSaves() == 0 && Read(Primary(4)) == Old && File.Exists(Pending(4)), "oversized pending rejected");

            // 5. Equal timestamps (coarse filesystem clocks) should still recover.
            Put(Pending(4), Fresh); Age(Primary(4), TimeSpan.FromMinutes(10)); Age(Twin(4), TimeSpan.FromMinutes(10)); Age(Pending(4), TimeSpan.FromMinutes(10));
            Check(HKSaves.RecoverPendingSaves() == 1 && Read(Primary(4)) == Fresh, "equal timestamps recover");

            // 6. Only slots 1..4; other names are not touched.
            Put(Path.Combine(root, "user0.dat"), Old); Put(Path.Combine(root, "user0.dat.new"), Fresh);
            Put(Path.Combine(root, "user5.dat"), Old); Put(Path.Combine(root, "user5.dat.new"), Fresh);
            Check(HKSaves.RecoverPendingSaves() == 0 && Read(Path.Combine(root, "user0.dat")) == Old &&
                  Read(Path.Combine(root, "user5.dat")) == Old, "only slots 1..4 considered");

            // 7. Twin exists without primary: preserve old twin in archive, publish both.
            Put(Twin(4), "OLD TWIN"); Age(Twin(4), TimeSpan.FromMinutes(2)); Put(Pending(4), Fresh);
            Check(HKSaves.RecoverPendingSaves() == 1 && Read(Primary(4)) == Fresh && Read(Twin(4)) == Fresh, "missing primary restored when twin exists");
            string a4last = Directory.GetDirectories(Path.Combine(root, "hkrecovery")).Where(d => d.Contains("-slot4")).OrderByDescending(d => d).First();
            Check(Read(Path.Combine(a4last, Path.GetFileName(Twin(4)))) == "OLD TWIN", "old twin archived");
            Check(Directory.GetDirectories(Path.Combine(root, "hkrecovery")).Count(d => d.Contains("-slot4")) == 2, "rapid repeat recovery uses a unique archive folder");
        }
        finally
        {
            try { Directory.Delete(root, true); } catch { }
        }
        Console.WriteLine($"RESULT: {passed} passed, {failed} failed");
        Environment.ExitCode = failed == 0 ? 0 : 1;
    }
}
