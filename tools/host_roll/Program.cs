// SPDX-License-Identifier: MPL-2.0
using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.Json;
using System.Threading;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless;
using Avalonia.Input;
using Avalonia.Media.Imaging;
using Avalonia.Threading;
using Avalonia.VisualTree;
using OpenUtau.Classic;
using OpenUtau.App.Controls;
using OpenUtau.App.ViewModels;
using OpenUtau.App.Views;
using OpenUtau.Core;
using OpenUtau.Core.Doc;
using OpenUtau.Core.Render;
using OpenUtau.Core.Util;
using OpenUtau.UiTest;

public static partial class Roll {
    static void Check(bool value, string message) {
        if (!value) throw new Exception(message);
    }
    // Before the host attaches the two view models, Avalonia logs transient
    // binding warnings. Record just these, and fail other errors at every stage.
    static bool opening;
    static bool StartupBinding(string error) => opening &&
        error.StartsWith("Avalonia Binding on ", StringComparison.Ordinal) &&
        (error.Contains("PlaybackViewModel, Value is null.") || error.Contains("SearchNoteViewModel"));
    static void Flush() {
        HeadlessUi.Flush();
        var errors = HeadlessUi.Errors.Snapshot().Where(e => !StartupBinding(e)).ToArray();
        Check(errors.Length == 0, string.Join("\n", errors.Take(3)));
    }
    static void Wait(string label, Func<bool> condition, int seconds = 15) {
        var sw = Stopwatch.StartNew();
        while (true) {
            Flush();
            if (condition()) break;
            if (sw.Elapsed.TotalSeconds > seconds) throw new TimeoutException(label);
            Thread.Sleep(30);
        }
        Console.WriteLine($"{label} ({sw.Elapsed.TotalSeconds:F2}s)");
    }
    static void KeyStroke(Window w, Key key, PhysicalKey code, bool ctrl = false, bool shift = false) {
        var modifiers = ctrl ? RawInputModifiers.Control : shift ? RawInputModifiers.Shift : RawInputModifiers.None;
        w.KeyPress(key, modifiers, code, null);
        w.KeyRelease(key, modifiers, code, null);
        Flush();
    }
    static Point Hit(Window w, Control control, Point local) {
        Check(control.IsEffectivelyVisible && new Rect(control.Bounds.Size).Contains(local), "clipped control " + control);
        var point = control.TranslatePoint(local, w)!.Value;
        var hit = w.InputHitTest(point) as Visual;
        Check(hit == control || (hit != null && hit.GetVisualAncestors().Contains(control)), "wrong hit target");
        return point;
    }
    static void Click(Window w, Control control, Point local, int count = 1) {
        var point = Hit(w, control, local);
        Console.WriteLine($"click x{count} {control.GetType().Name}");
        for (int i = 0; i < count; ++i) {
            w.MouseDown(point, MouseButton.Left);
            w.MouseUp(point, MouseButton.Left);
        }
        Flush();
    }
    static VoicePartDoc Part => (VoicePartDoc)DocManager.Inst.ProjectDoc.Parts.Single();
    static ulong Ready(params ulong[] except) {
        RenderProjection View() => RenderView.Inst.Current(Part.Id);
        Wait("GAS render", () => View().Ready && View().Phrases.Count == 1 &&
            View().Phrases[0].Rendered && !except.Contains(View().Phrases[0].Hash), 180);
        var hash = View().Phrases[0].Hash;
        Console.WriteLine($"rendered {hash:x16}");
        return hash;
    }
    // The host keeps foreground workers alive after the headless window closes.
    public static void Main(string[] args) => Environment.Exit(Execute(args));
    static int Execute(string[] args) {
        try {
            Check(args.Length == 3 && args[1] is "recover" or "edit" or "drag" or "reopen" or "lines" or "lines-reopen",
                "expected source, recover|edit|drag|reopen|lines|lines-reopen and new output directory");
            var directory = Path.GetFullPath(args[2]);
            Check(!Directory.Exists(directory), "use a new run directory");
            Directory.CreateDirectory(directory);
            var path = Path.Combine(directory, "roll.ustx");
            File.Copy(args[0], path);
            if (args[1] == "recover") File.Copy(args[0] + ".history", path + ".history");
            if (args[1] is "drag" or "lines") {
                var temp = Directory.CreateDirectory(Path.Combine(directory, "temp")).FullName;
                Environment.SetEnvironmentVariable("TMP", temp);
                Environment.SetEnvironmentVariable("TEMP", temp);
            }
            Environment.SetEnvironmentVariable("GAS_HOST_REQUEST_DUMP_DIR", Path.Combine(directory, "requests"));
            Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
            HeadlessUi.Run(() => Run(path, args[1]));
            Console.WriteLine("PASS " + args[1]);
            return 0;
        } catch (Exception ex) {
            Console.WriteLine(ex);
            return 1;
        }
    }
    static void Run(string path, string mode) {
        bool edit = mode is not ("reopen" or "lines-reopen");
        bool lines = mode is "lines" or "lines-reopen";
        var prefs = Preferences.Default;
        var bank = Path.TrimEndingDirectorySeparator(Path.GetFullPath(Environment.GetEnvironmentVariable("GAS_TEST_ZHIZI")!));
        prefs.AdditionalSingerPath = Path.GetDirectoryName(bank)!;
        prefs.DetachPianoRoll = false;
        prefs.PreRender = true;
        prefs.PlayTone = false;
        prefs.DawAutoConnect = false;
        prefs.LockStartTime = 0;
        prefs.PlaybackAutoScroll = 0;
        // Same initialization as SplashWindow, without a system audio device.
        UpdaterDialog.CheckForUpdateEnabled = false;
        var doc = DocManager.Inst;
        ToolsManager.Inst.Initialize();
        doc.Initialize(Thread.CurrentThread, action => Dispatcher.UIThread.Post(action));
        doc.AddSubscriber(HeadlessUi.Errors);
        SingerManager.Inst.Initialize();
        var singer = SingerManager.Inst.GetSinger("Zhizi");
        Check(singer != null && string.Equals(Path.TrimEndingDirectorySeparator(singer.Location),
            bank, StringComparison.OrdinalIgnoreCase), "unexpected singer directory");
        var window = new MainWindow { Width = 1600, Height = 1100 };
        window.Show();
        LoadingWindow.InitializeLoadingWindow();
        var vm = (MainWindowViewModel)window.DataContext!;
        vm.OpenProject(new[] { path }, recoverUncommittedHistory: mode == "recover");
        vm.Page = 1;
        Flush();
        int Tracks() => doc.ProjectDoc.Tracks.Length;
        Console.WriteLine($"opened {window.Title} tracks={Tracks()}");
        if (mode == "recover") {
            Check(Tracks() == 2 && doc.GetUndoState(out var key) && key == "command.track.add", "unexpected WAL head");
            KeyStroke(window, Key.Z, PhysicalKey.Z, true);
            Console.WriteLine($"one Ctrl+Z tracks={Tracks()}");
        }
        Check(Tracks() == 1 && Part.Notes.Length == 8 && Part.Notes[1].Tone == (edit || lines ? 68 : 69), "invalid project");
        var part = window.GetVisualDescendants().OfType<Control>().Single(c => c.GetType().Name == "PartControl");
        opening = true;
        Click(window, part, new Point(part.Bounds.Width / 2, part.Bounds.Height / 2), 2);
        PianoRoll? FindRoll() => window.GetVisualDescendants().OfType<PianoRoll>().SingleOrDefault();
        Wait("PianoRoll", () => FindRoll()?.ViewModel.NotesViewModel.PartId == Part.Id && !LoadingWindow.IsLoading());
        var roll = FindRoll()!;
        Check(roll.ViewModel.PlaybackViewModel == vm.PlaybackViewModel, "missing playback binding");
        Console.WriteLine($"initialization binding warnings={HeadlessUi.Errors.Snapshot().Count}");
        File.WriteAllLines(Path.ChangeExtension(path, "bindings.log"), HeadlessUi.Errors.Snapshot());
        HeadlessUi.Errors.Clear();
        opening = false;
        var notes = roll.ViewModel.NotesViewModel;
        notes.TickWidth = 0.24;
        notes.TickOffset = 0;
        notes.TrackOffset = notes.TrackCount - 1 - 72;
        notes.ShowWaveform = true;
        if (lines) notes.ShowPhoneme = true;
        Flush();
        var initial = Ready();
        var directory = Path.GetDirectoryName(path)!;
        var requests = Environment.GetEnvironmentVariable("GAS_HOST_REQUEST_DUMP_DIR")!;
        void Snapshot(ulong hash, string name) {
            File.Copy(Path.Combine(requests, $"phrase-{hash:x16}.json"), Path.Combine(directory, name + ".json"));
        }
        Snapshot(initial, "initial");
        var playback = PlaybackManager.Inst;
        var audio = new TestOutput();
        if (mode == "lines") {
            playback.AudioOutput = audio;
            var updated = DragLines(window, roll, directory, initial, Snapshot);
            Snapshot(updated, "edited");
            KeyStroke(window, Key.S, PhysicalKey.S, true);
            Wait("saved phoneme offsets", () => doc.ChangesSaved && File.ReadAllText(path).Contains("offset: -25"));
        } else if (edit) {
            var canvas = roll.GetVisualDescendants().OfType<Control>().Single(c => c.GetType().Name == "NotesCanvas");
            var target = Part.Notes[1];
            Point Center() => notes.TickToneToPoint(target.Position + target.Duration / 2, target.Tone)
                + new Point(0, notes.TrackHeight / 2);
            if (mode == "drag") {
                playback.AudioOutput = audio;
                StartAndPause(window, audio);
                KeyStroke(window, Key.Space, PhysicalKey.Space);
                Check(playback.OutputActive && playback.PlayingMaster, "resume");
                KeyStroke(window, Key.D1, PhysicalKey.Digit1);
                Check(roll.ViewModel.EditTool.CurrentTool == EditTools.CursorTool, "cursor tool");
                var pt = Center();
                Console.WriteLine($"drag tick {notes.PointToTick(pt)} tone {notes.PointToTone(pt)} offset {notes.TickOffset}");
                Stroke(window, canvas, pt, pt - new Point(0, notes.TrackHeight));
            } else {
                Click(window, canvas, Center());
                KeyStroke(window, Key.Up, PhysicalKey.ArrowUp);
            }
            Check(notes.Selection.Count == 1 && notes.Selection.Contains(target.Id), "wrong note selected");
            Check(Part.Notes[1].Tone == 69, "transpose");
            KeyStroke(window, Key.Z, PhysicalKey.Z, true);
            Check(Part.Notes[1].Tone == 68, "undo");
            KeyStroke(window, Key.Y, PhysicalKey.Y, true);
            Check(Part.Notes[1].Tone == 69, "redo");
            Console.WriteLine("note[1] 68 -> 69 -> 68 -> 69");
            var updated = mode == "drag"
                ? DrawDuringRender(window, roll, canvas, directory, initial, Snapshot)
                : Ready(initial);
            Snapshot(updated, "edited");
            KeyStroke(window, Key.S, PhysicalKey.S, true);
            Wait("Ctrl+S saved", () => doc.ChangesSaved && File.ReadAllText(path).Contains("tone: 69"));
        }
        Check(Tracks() == 1, "unexpected extra track");
        notes.TickOffset = 0;
        Flush();
        var wave = roll.GetVisualDescendants().OfType<Control>().Single(c => c.GetType().Name == "WaveformImage");
        var corner = wave.TranslatePoint(default, window)!.Value;
        Check(window.RenderScaling == 1 && wave.IsEffectivelyVisible, "unexpected headless display");
        var layout = new {
            x = corner.X, y = corner.Y, width = wave.Bounds.Width, height = wave.Bounds.Height,
            origin = notes.TickOrigin, offset = notes.TickOffset, scale = notes.TickWidth
        };
        File.WriteAllText(Path.Combine(directory, "wave.json"), JsonSerializer.Serialize(layout));
        foreach (var show in new[] { false, true }) {
            notes.ShowWaveform = show;
            Flush();
            using var frame = window.CaptureRenderedFrame()!;
            frame.Save(Path.Combine(directory, show ? "wave-on.png" : "wave-off.png"),
                PngBitmapEncoderOptions.Default);
        }
        if (mode is "drag" or "lines") {
            vm.PlaybackViewModel.MovePlayPos(0);
            KeyStroke(window, Key.Space, PhysicalKey.Space);
            Wait("edited playback", () => playback.OutputActive && !playback.StartingToPlay);
            var stereo = audio.Read(264600);
            File.WriteAllBytes(Path.Combine(directory, "playback.f32"),
                System.Runtime.InteropServices.MemoryMarshal.AsBytes(stereo.AsSpan()).ToArray());
            playback.StopPlayback();
        } else if (!edit) {
            var export = Path.Combine(directory, "Export", "roll.wav");
            var task = PlaybackManager.Inst.RenderToFiles(doc.ProjectDoc, export);
            Wait("export", () => task.IsCompleted, 180);
            task.GetAwaiter().GetResult();
            Check(File.Exists(Path.Combine(directory, "Export", "roll_Track1.wav")), "no WAV");
        }
        window.Close();
        Flush();
    }
}
