using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using Microsoft.Win32;

namespace FrameWarp;

public partial class MainWindow : Window
{
    string? bin;
    Setup? plan;
    CancellationTokenSource? job;
    bool done, quit;
    TextBlock[] rows => [Opti, Shade, Dxc, Mod, Ini];

    public MainWindow()
    {
        InitializeComponent();
        MaxHeight = SystemParameters.WorkArea.Height;
        Loaded += (_,_) => {
            try
            {
                var path = Environment.GetCommandLineArgs().Skip(1).FirstOrDefault();
                bin = path != null ? Locations.Bin(path) : Locations.DetectGame();
            }
            catch (Exception err) { Error(err); return; }
            Refresh();
        };
        // Back from installing OptiScaler or from closing the game.
        Activated += (_,_) => { if (IsLoaded && job == null && !done && plan is not { HasOpti: true }) Refresh(); };
        Closing += (_,e) => {
            if (job == null) return;
            quit = e.Cancel = true;
            job.Cancel();
        };
    }

    void Refresh()
    {
        done = false;
        Go.IsEnabled = false;
        Go.Content = "Install";
        Remove.Visibility = Get.Visibility = Visibility.Collapsed;
        Bar.Value = 0;
        Status.Foreground = Foreground;
        Status.ToolTip = null;
        Folder.Text = bin ?? "Select Cyberpunk2077.exe";
        Folder.ToolTip = bin;
        Addon.Text = "Frame Warp for AMD  ·  " + Packages.Version;
        Hint.Text = "Only use Frame Warp in single player.";
        foreach (var row in rows) row.Text = "—";
        plan = null;
        if (bin == null) { Status.Text = "The game was not found. Click Browse and select Cyberpunk2077.exe in bin\\x64."; return; }
        try
        {
            plan = new Setup(bin);
            Opti.Text = plan.HasOpti ? "Found" : "Missing";
            Shade.Text = plan.HasShade ? "Ready" : "Download";
            Dxc.Text = plan.HasDxc ? "Ready" : "Download";
            Mod.Text = plan.Current ? "Ready" : plan.HasAddon ? "Update" : "Install";
            Ini.Text = !plan.HasOpti ? "—" : plan.OptiReady ? "Ready" : "Set";
            Remove.Visibility = plan.Managed ? Visibility.Visible : Visibility.Collapsed;
            if (!plan.HasOpti)
            {
                Hint.Text = "OptiScaler turns the game’s DLSS Frame Generation into AMD’s. It is a separate project and is not part of this setup. " +
                    "Install it into the game folder by following its own guide, including fakenvapi, then come back to this window.";
                Get.Visibility = Visibility.Visible;
            }
            else if (!plan.HasNvapi)
                Hint.Text = "fakenvapi was not found. Without it the game may not offer DLSS Frame Generation on an AMD card. OptiScaler’s guide explains how to add it.";
            plan.Check();
            Go.Content = plan.Complete ? "Check again" : plan.HasAddon ? "Update" : "Install";
            Status.Text = plan.Complete ? "Everything is installed." : "Close Cyberpunk 2077 before you continue.";
            Go.IsEnabled = true;
        }
        catch (Exception err) { Error(err); }
    }

    void Choose(object sender, RoutedEventArgs e)
    {
        var pick = new OpenFileDialog { Title = "Select Cyberpunk2077.exe in bin\\x64", Filter = "Cyberpunk 2077|Cyberpunk2077.exe" };
        if (pick.ShowDialog(this) != true) return;
        try { bin = Locations.Bin(pick.FileName); Refresh(); }
        catch (Exception err) { Error(err); }
    }

    void OpenOpti(object sender, RoutedEventArgs e)
    {
        try { Process.Start(new ProcessStartInfo("https://github.com/optiscaler/OptiScaler") { UseShellExecute = true }); }
        catch (Exception err) { Error(err); }
    }

    void ShowStage(Stage stage)
    {
        if (job == null) return;
        Status.Text = stage.Text;
        Bar.Value = stage.Step + .35;
        for (var n = 1; n < rows.Length; n++)
        {
            if (n < stage.Step) rows[n].Text = "Ready";
            if (n == stage.Step) rows[n].Text = "Working…";
        }
        Cancel.IsEnabled = stage.Step < 4;
    }

    async void Run(object sender, RoutedEventArgs e)
    {
        if (done) { Close(); return; }
        if (plan == null || job != null) return;
        using var cancel = new CancellationTokenSource();
        job = cancel;
        Go.IsEnabled = Remove.IsEnabled = Browse.IsEnabled = false;
        Cancel.IsEnabled = true;
        Cancel.Visibility = Visibility.Visible;
        Status.Foreground = Foreground;
        Status.Text = "Checking the game folder…";
        var progress = new Progress<Stage>(ShowStage);
        try
        {
            var now = new Setup(bin!);
            await Task.Run(() => now.Install(progress,cancel.Token));
            job = null;
            Refresh();
            if (plan is not { Complete: true }) throw new IOException("Something is missing after the install. Check the game folder.");
            Bar.Value = 5;
            Status.Text = "Frame Warp is installed. Press F10 in the game to turn it off and on.";
            Hint.Text = "One last step is in the game. Open the graphics settings, turn on DLSS, then turn on DLSS Frame Generation and set it to 2x. " +
                "The names say DLSS, but your card runs AMD’s version." + (plan.HasNvapi ? "" : " If the game does not offer it, add fakenvapi from OptiScaler’s guide.");
            done = true;
            Go.Content = "Finish";
        }
        catch (OperationCanceledException)
        {
            job = null;
            Refresh();
            Status.Text = cancel.IsCancellationRequested ? "Cancelled. Nothing was installed." : "The download took too long. Check your connection and try again.";
        }
        catch (Exception err) { job = null; Refresh(); Error(err); }
        finally
        {
            job = null;
            Cancel.Visibility = Visibility.Collapsed;
            Browse.IsEnabled = Remove.IsEnabled = true;
            if (quit) Close();
        }
    }

    void Error(Exception err)
    {
        Status.Foreground = new SolidColorBrush(Color.FromRgb(255,158,127));
        Status.Text = err switch {
            UnauthorizedAccessException => "Windows did not allow changes in the game folder. Right-click this program and choose Run as administrator.",
            System.Net.Http.HttpRequestException => "A download failed. Check your connection and try again.",
            _ => err.Message
        };
        Status.ToolTip = err.Message;
    }

    void Stop(object sender, RoutedEventArgs e) => job?.Cancel();

    void Uninstall(object sender, RoutedEventArgs e)
    {
        if (plan == null || MessageBox.Show(this, "Remove what this setup installed here?\n\n" + bin +
            "\n\nOptiScaler, files that were there before and your settings stay.", "Uninstall Frame Warp", MessageBoxButton.YesNo,
            MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes) return;
        try
        {
            var kept = new Setup(bin!).Remove();
            Refresh();
            Status.Text = kept.Length == 0 ? "Frame Warp was removed." : "Frame Warp was removed. These files stayed because they changed or another add-on uses them: " + string.Join(", ",kept);
        }
        catch (Exception err) { Refresh(); Error(err); }
    }
}
