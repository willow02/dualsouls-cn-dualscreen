// Minimal stand-ins so the real Assets/HKSaves.cs can be compiled and its pure
// filesystem recovery code tested on a desktop. These are NOT Android APIs.
using System;
using System.Collections;

namespace UnityEngine
{
    public static class Application
    {
        public static string persistentDataPath { get; set; } = "";
    }

    public static class Debug
    {
        public static void Log(object value) { }
        public static void LogWarning(object value) { }
        public static void LogError(object value) { }
    }

    public sealed class WaitForSecondsRealtime
    {
        public WaitForSecondsRealtime(float seconds) { }
    }
}

public static class HKManifest
{
    public const string GameVersion = "1.5.12620";
}

public sealed class AndroidJavaObject : IDisposable
{
    public AndroidJavaObject(string className) { }
    public T CallStatic<T>(string method, params object[] args) { return default(T); }
    public void CallStatic(string method, params object[] args) { }
    public T Call<T>(string method, params object[] args) { return default(T); }
    public void Call(string method, params object[] args) { }
    public void Dispose() { }
}

public sealed class AndroidJavaClass : IDisposable
{
    public AndroidJavaClass(string className) { }
    public T CallStatic<T>(string method, params object[] args) { return default(T); }
    public void CallStatic(string method, params object[] args) { }
    public T Call<T>(string method, params object[] args) { return default(T); }
    public void Call(string method, params object[] args) { }
    public void Dispose() { }
}

public sealed class FakeActivity
{
    public T Call<T>(string method, params object[] args) { return default(T); }
}

public sealed class FakePicker
{
    public T CallStatic<T>(string method, params object[] args) { return default(T); }
    public void CallStatic(string method, params object[] args) { }
}

public static class HKProvision
{
    public const string PICK_FOLDER_RESULT = "test-folder-result";
    public const string PICK_FILE_RESULT = "test-file-result";
    public static FakeActivity Activity = new FakeActivity();
    public static FakePicker Picker = new FakePicker();
    public static bool Ready() { return false; }
    public static object WaitForPick(string result, Action<string> callback) { return null; }
}

public sealed class HKBoot
{
    public object StartCoroutine(IEnumerator routine) { return null; }
    public void OnFailed(string message) { }
    public void OnPicking(string message) { }
    public void OnProgress(string message, float progress) { }
    public void OnDone(string message) { }
    public void OnCancelled() { }
}
