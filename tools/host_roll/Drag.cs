// SPDX-License-Identifier: MPL-2.0
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless;
using Avalonia.Input;
using Avalonia.VisualTree;
using NAudio.Wave;
using OpenUtau.App.Controls;
using OpenUtau.Audio;
using OpenUtau.Core;
using OpenUtau.Core.Render;
using OpenUtau.Core.Util;

public static partial class Roll {
    // The host builds the real playback mix. Pull it on demand, without opening
    // a device or depending on the machine's playback speed.
    sealed class TestOutput : IAudioOutput {
        ISampleProvider? source;
        volatile PlaybackState state;
        long frames;
        public PlaybackState PlaybackState => state;
        public int DeviceNumber => 0;
        public List<AudioOutputDevice> GetOutputDevices() => new();
        public void SelectDevice(Guid guid, int deviceNumber) => throw new NotSupportedException();
        public long GetPosition() => frames * sizeof(float);
        public void Init(ISampleProvider provider) {
            source = provider;
            frames = 0;
        }
        public void Play() => state = PlaybackState.Playing;
        public void Pause() => state = PlaybackState.Paused;
        public void Stop() => state = PlaybackState.Stopped;
        public float[] Read(int count) {
            Check(state == PlaybackState.Playing && source?.WaveFormat is { Channels: 2, SampleRate: 44100 },
                "missing stereo host mix");
            var stereo = new float[count * 2];
            var buffer = new float[1024];
            for (int i = 0; i < stereo.Length;) {
                int n = Math.Min(buffer.Length, stereo.Length - i);
                Check(source!.Read(buffer, 0, n) == n, $"short playback read at {i}");
                Array.Copy(buffer, 0, stereo, i, n);
                i += n;
            }
            frames += count;
            Check(stereo.All(float.IsFinite) && stereo.Any(v => v != 0), "invalid or silent host mix");
            return stereo;
        }
    }

    static void StartAndPause(Window window, TestOutput audio) {
        var player = PlaybackManager.Inst;
        KeyStroke(window, Key.Space, PhysicalKey.Space);
        Wait("cached playback", () => player.OutputActive && !player.StartingToPlay);
        Check(player.StartTick == 0, "unexpected start position");
        audio.Read(110250);
        player.UpdatePlayPos();
        KeyStroke(window, Key.Space, PhysicalKey.Space);
        Check(!player.PlayingMaster && audio.PlaybackState == PlaybackState.Paused &&
            Math.Abs(DocManager.Inst.playPosTick - 2400) <= 1, "pause at 2.5 s");
        Console.WriteLine($"paused at tick {DocManager.Inst.playPosTick}");
    }

    static void Stroke(Window window, Control canvas, params Point[] points) {
        var path = points.Select(p => Hit(window, canvas, p)).ToArray();
        window.MouseMove(path[0]);
        window.MouseDown(path[0], MouseButton.Left);
        foreach (var p in path.Skip(1)) window.MouseMove(p, RawInputModifiers.LeftMouseButton);
        window.MouseUp(path[^1], MouseButton.Left);
        Flush();
        Check(!DocManager.Inst.HasOpenUndoGroup, "unfinished stroke");
    }

    static ulong DragLines(Window window, PianoRoll roll, string directory,
            ulong initial, Action<ulong, string> snapshot) {
        var canvas = roll.GetVisualDescendants().OfType<Control>().Single(c => c.GetType().Name == "PhonemeCanvas");
        var notes = roll.ViewModel.NotesViewModel;
        var id = Part.Id;
        var planner = PlaybackManager.Inst.MixPlanner;
        var temp = Path.Combine(directory, "temp", "GAS", "host-render");
        // In the Zhizi fixture the first 好 owns both the transitional VC
        // and the CV. Y=47 lies on the line, away from envelope handles.
        Point At(int tick) => new Point(notes.TickToneToPoint(tick + .25, 0).X, 47);
        void Move(int from, int to) => Stroke(window, canvas, At(from), At(to));
        void Offsets(int c, int v) {
            int Offset(int i) => Part.Notes[2].PhonemeOverrides.FirstOrDefault(o => o.Index == i).Offset ?? 0;
            Check(Offset(0) == c && Offset(1) == v, $"expected C/V {c}/{v}, got {Offset(0)}/{Offset(1)}");
            Console.WriteLine($"VC/CV offsets {c}/{v}");
        }
        Offsets(0, 0);
        Move(1848, 1823);
        Offsets(-25, 0);
        var cOnly = Ready(initial);
        snapshot(cOnly, "c-only");
        KeyStroke(window, Key.Z, PhysicalKey.Z, true);
        Offsets(0, 0);
        Check(Ready(cOnly) == initial, "undo C hash");
        KeyStroke(window, Key.Y, PhysicalKey.Y, true);
        Offsets(-25, 0);
        Check(Ready(initial) == cOnly, "redo C hash");
        KeyStroke(window, Key.Z, PhysicalKey.Z, true);
        Offsets(0, 0);
        Check(Ready(cOnly) == initial, "second undo C hash");
        Move(1920, 1939);
        Offsets(0, 19);
        var vOnly = Ready(initial, cOnly);
        snapshot(vOnly, "v-only");

        ulong pending = 0;
        bool published = false;
        string? native = null;
        using var watch = RenderView.Inst.Observe(view => {
            if (view.PartId == id && view.Phrases.Any(p => p.Hash == pending && p.Rendered)) published = true;
        });
        Move(1848, 1836);
        Offsets(-12, 19);
        Wait("intermediate C/V render in progress", () => {
            var view = RenderView.Inst.Current(id);
            if (view.Phrases.Count != 1 || view.Phrases[0].Hash == vOnly || !Directory.Exists(temp)) return false;
            pending = view.Phrases[0].Hash;
            Check(!view.Ready && pending != initial && pending != cOnly, "stale phoneme hash");
            native = Directory.EnumerateDirectories(temp, $"{pending:x16}-*")
                .SingleOrDefault(p => File.Exists(Path.Combine(p, "align", "f0.f32")));
            return native != null;
        }, 60);
        snapshot(pending, "pending");
        Check(!File.Exists(Path.Combine(native!, "render.f32")), "late edit");
        Move(1836, 1823);
        Offsets(-25, 19);
        Wait("superseded native directory released", () => !Directory.Exists(native));
        var result = Ready(initial, cOnly, vOnly, pending);
        Check(!published && !planner.TryGetPhrasePcm(id, pending, out _) &&
            planner.TryGetPhrasePcm(id, result, out _), "incorrect PCM after phoneme edit");
        Console.WriteLine($"obsolete C/V request {pending:x16} absent from cache and rendered projections");
        return result;
    }

    static ulong DrawDuringRender(Window window, PianoRoll roll, Control canvas, string directory,
            ulong initial, Action<ulong, string> snapshot) {
        var player = PlaybackManager.Inst;
        var planner = player.MixPlanner;
        var id = Part.Id;
        var temp = Path.Combine(directory, "temp", "GAS", "host-render");
        var notes = roll.ViewModel.NotesViewModel;
        ulong pending = 0;
        string? native = null;
        bool published = false;
        using var watch = RenderView.Inst.Observe(view => {
            if (view.PartId == id && view.Phrases.Any(p => p.Hash == pending && p.Rendered)) published = true;
        });
        // A diagnostic JSON alone would not prove that the child had started.
        // Native GAS writes the F0 file after preparation and before synthesis.
        Wait("note render in progress", () => {
            var view = RenderView.Inst.Current(id);
            if (view.Phrases.Count != 1 || view.Phrases[0].Hash == initial || !Directory.Exists(temp)) return false;
            pending = view.Phrases[0].Hash;
            Check(!view.Ready, "missed in-flight note render");
            native = Directory.EnumerateDirectories(temp, $"{pending:x16}-*")
                .SingleOrDefault(p => File.Exists(Path.Combine(p, "align", "f0.f32")));
            return native != null;
        }, 60);
        snapshot(pending, "note");
        File.Copy(Path.Combine(native!, "align", "f0.f32"), Path.Combine(directory, "note-f0.f32"));
        Check(player.PlayingMaster && player.OutputActive, "playback stopped during note drag");
        KeyStroke(window, Key.Space, PhysicalKey.Space);
        Check(player.AudioOutput.PlaybackState == PlaybackState.Paused, "pause before drawing");
        KeyStroke(window, Key.D1, PhysicalKey.Digit1, shift: true);
        Check(roll.ViewModel.EditTool.CurrentTool == EditTools.DrawPitchTool, "PITD tool");
        // Draw over the middle of the second 你. A fraction of a tick avoids
        // rounding down to the preceding tick on the canvas round trip.
        Point At(int tick, double tone) => notes.TickToneToPoint(tick + 0.25, tone)
            + new Point(0, notes.TrackHeight / 2);
        Check(Directory.Exists(native) && !File.Exists(Path.Combine(native!, "render.f32")), "late edit");
        Stroke(window, canvas, At(3000, 65), At(3060, 65.6), At(3120, 65), At(3180, 64.4), At(3240, 65));
        var curve = Part.FindCurve("pitd")!;
        Console.WriteLine($"PITD {string.Join(",", curve.Xs)} / {string.Join(",", curve.Ys)}");
        Check(curve.Sample(3060, 0) == 60 && curve.Sample(3180, 0) == -60, "wrong PITD stroke");
        Wait("paused session invalidated", () => !player.PlayingMaster &&
            player.AudioOutput.PlaybackState == PlaybackState.Stopped);
        Wait("superseded native directory released", () => !Directory.Exists(native));
        Check(!planner.TryGetPhrasePcm(id, pending, out _) && !published, "stale note PCM");
        KeyStroke(window, Key.Z, PhysicalKey.Z, true);
        Check(Part.FindCurve("pitd")!.Sample(3060, 0) == 0 && Part.Notes[1].Tone == 69, "undo PITD");
        KeyStroke(window, Key.Y, PhysicalKey.Y, true);
        var restored = Part.FindCurve("pitd")!;
        Check(curve.Xs.SequenceEqual(restored.Xs) && curve.Ys.SequenceEqual(restored.Ys), "redo PITD");
        KeyStroke(window, Key.D1, PhysicalKey.Digit1);
        var result = Ready(initial, pending);
        Check(!published && !planner.TryGetPhrasePcm(id, pending, out _) &&
            planner.TryGetPhrasePcm(id, result, out _), "incorrect PCM publication");
        Console.WriteLine($"superseded {pending:x16} absent from cache and rendered projections");
        return result;
    }
}
