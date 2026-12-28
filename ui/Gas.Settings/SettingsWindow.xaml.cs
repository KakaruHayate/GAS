using System.Globalization;
using System.IO;
using System.Text;
using System.Windows;

namespace Gas.Settings;

public partial class SettingsWindow : Window
{
    private static readonly string SettingsPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "GAS", "settings.ini");

    public SettingsWindow()
    {
        InitializeComponent();
        LoadSettings();
    }

    private static bool TryAlpha(string text, out double value) =>
        double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out value)
        && double.IsFinite(value) && value > 0.0 && value <= 2.0;

    private static bool TryThreshold(string text, out double value) =>
        double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out value)
        && double.IsFinite(value) && value >= 0.0 && value <= 1.0;

    private void LoadSettings()
    {
        int steps = 4;
        double alpha = 1.0;
        double threshold = 0.06;
        try
        {
            if (File.Exists(SettingsPath))
                foreach (var raw in File.ReadAllLines(SettingsPath))
                {
                    var pair = raw.Trim().Split('=', 2);
                    if (pair.Length != 2) continue;
                    if (pair[0] == "steps" && int.TryParse(pair[1], NumberStyles.None, CultureInfo.InvariantCulture, out var value) && value is 1 or 2 or 4 or 8)
                        steps = value;
                    else if (pair[0] == "warp_alpha" && TryAlpha(pair[1], out var parsedAlpha))
                        alpha = parsedAlpha;
                    else if (pair[0] == "astraf0_threshold" && TryThreshold(pair[1], out var parsedThreshold))
                        threshold = parsedThreshold;
                }
        }
        catch (IOException) { StatusText.Text = "读取设置失败，已载入默认值。"; }
        StepsBox.Text = steps.ToString(CultureInfo.InvariantCulture);
        AlphaBox.Text = alpha.ToString("R", CultureInfo.InvariantCulture);
        ThresholdBox.Text = threshold.ToString("R", CultureInfo.InvariantCulture);
    }

    private void Apply_Click(object sender, RoutedEventArgs e)
    {
        if (!int.TryParse(StepsBox.Text, NumberStyles.None, CultureInfo.InvariantCulture, out var steps) || steps is not (1 or 2 or 4 or 8))
        {
            StatusText.Text = "请输入 1、2、4 或 8 步（MeanFlow）。";
            StepsBox.Focus();
            StepsBox.SelectAll();
            return;
        }
        if (!TryAlpha(AlphaBox.Text.Trim(), out var alpha))
        {
            StatusText.Text = "warp_alpha 必须是 0 < α ≤ 2 的有限数。";
            AlphaBox.Focus();
            AlphaBox.SelectAll();
            return;
        }
        if (!TryThreshold(ThresholdBox.Text.Trim(), out var threshold))
        {
            StatusText.Text = "astraf0_threshold 必须是 0 ≤ t ≤ 1 的有限数。";
            ThresholdBox.Focus();
            ThresholdBox.SelectAll();
            return;
        }
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath)!);
            var content = $"version=1{Environment.NewLine}" +
                          $"steps={steps}{Environment.NewLine}" +
                          $"warp_alpha={alpha.ToString("R", CultureInfo.InvariantCulture)}{Environment.NewLine}" +
                          $"astraf0_threshold={threshold.ToString("R", CultureInfo.InvariantCulture)}{Environment.NewLine}";
            var temp = SettingsPath + ".tmp";
            File.WriteAllText(temp, content, new UTF8Encoding(false));
            File.Move(temp, SettingsPath, true);
            StatusText.Text = "设置已保存，之后的 GAS 渲染会读取新配置。";
        }
        catch (IOException ex) { StatusText.Text = $"保存失败：{ex.Message}"; }
        catch (UnauthorizedAccessException ex) { StatusText.Text = $"保存失败：{ex.Message}"; }
    }

    private void Defaults_Click(object sender, RoutedEventArgs e)
    {
        StepsBox.Text = "4";
        AlphaBox.Text = "1";
        ThresholdBox.Text = "0.06";
        StatusText.Text = "已恢复默认值，点击“应用”后保存。";
    }
}
