using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Text.RegularExpressions;
using System.Windows.Forms;

internal sealed class Demo : Form
{
    private readonly TextBox number = new TextBox { Text = "335655090857496232110949" };
    private readonly NumericUpDown threads = new NumericUpDown { Maximum = 20, Value = 8 };
    private readonly NumericUpDown bound = new NumericUpDown { Minimum = 50, Maximum = 50000, Value = 900 };
    private readonly Button start = new Button { Text = "Factor" };
    private readonly TextBox output = new TextBox {
        Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
        Font = new Font("Consolas", 11)
    };

    private Demo()
    {
        Text = "Quadratic Sieve | Variant 24";
        ClientSize = new Size(820, 282);
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        Add(new Label { Text = "N (decimal)" }, 18, 22, 100, 22);
        Add(number, 124, 18, 350, 25);
        Add(new Label { Text = "Threads" }, 488, 22, 50, 22);
        Add(threads, 542, 18, 52, 25);
        Add(new Label { Text = "Bound" }, 607, 22, 43, 22);
        Add(bound, 656, 18, 64, 25);
        Add(start, 731, 16, 73, 28);
        Add(output, 18, 60, 786, 202);
        AcceptButton = start;
        start.Click += OnFactor;
        Shown += (sender, args) => start.PerformClick();
    }

    private void Add(Control control, int x, int y, int width, int height)
    {
        control.SetBounds(x, y, width, height);
        Controls.Add(control);
    }

    private async void OnFactor(object sender, EventArgs args)
    {
        if (!Regex.IsMatch(number.Text, @"\A[0-9]{1,31}\z"))
        {
            output.Text = "Enter a decimal integer.";
            return;
        }
        start.Enabled = false;
        output.Text = "Computing...";
        try
        {
            var info = new ProcessStartInfo {
                FileName = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "qs.exe"),
                Arguments = string.Format("{0} --threads {1:0} --bound {2:0}", number.Text, threads.Value, bound.Value),
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true
            };
            using (var process = Process.Start(info))
            {
                var stdout = process.StandardOutput.ReadToEndAsync();
                var stderr = process.StandardError.ReadToEndAsync();
                output.Text = (await stdout) + (await stderr);
            }
        }
        catch (Exception error)
        {
            output.Text = error.Message;
        }
        finally
        {
            start.Enabled = true;
        }
    }

    [STAThread]
    private static void Main()
    {
        Application.EnableVisualStyles();
        Application.Run(new Demo());
    }
}
