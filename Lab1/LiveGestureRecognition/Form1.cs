using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Ports;
using System.Text;
using System.Windows.Forms;

namespace LiveGestureRecognition
{
    // ======================================================================
    //  Form
    // ======================================================================

    public partial class Form1 : Form
    {
        // ---- sensor / protocol constants ----
        private const float COUNTS_CENTER = 127f;
        private const float COUNTS_PER_G = 65f;
        private const int SYNC_BYTE = 255;

        // Set this to your real sample rate (the title bar shows the measured rate once connected).
        private const int SAMPLE_RATE_HZ = 100;
        private const int SEQUENCE_TIMEOUT_MS = 3000;   // quiet time after the last direction before the sequence is judged
        private const int STATS_WINDOW = 100;
        private const int MAX_RAW_TEXT = 2000;

        private enum DataStream { LEAD, Ax, Ay, Az }

        // ---- serial / frame parsing ----
        private readonly ConcurrentQueue<int> dataQueue = new ConcurrentQueue<int>();
        private DataStream nextDataStream = DataStream.LEAD;
        private int rawAx, rawAy, rawAz;

        // ---- detection ----
        private readonly DirectionDetector detector = new DirectionDetector();
        private readonly List<string> finalizedGestures = new List<string>();
        private int samplesSinceGesture;
        private bool capturing;

        // ---- UI plumbing ----
        private readonly Timer myTimer = new Timer();
        private string baseTitle = "";
        private int lastAx, lastAy, lastAz;
        private bool haveSample;

        // ---- rate measurement ----
        private readonly Stopwatch rateWatch = Stopwatch.StartNew();
        private int sampleCount;

        // ---- rolling window stats (min/max/mean over STATS_WINDOW samples) ----
        private int statCount;
        private int minX, maxX, minY, maxY, minZ, maxZ;
        private long sumX, sumY, sumZ;

        // ---- gesture vocabulary ----
        // Steps are listed WITHOUT consecutive repeats (repeats are collapsed before matching).
        private class GesturePattern
        {
            public readonly string Name;
            public readonly string[] Steps;
            public GesturePattern(string name, params string[] steps) { Name = name; Steps = steps; }
        }

        private readonly List<GesturePattern> patterns = new List<GesturePattern>
        {
            new GesturePattern("Hand Up",    "POS_Z"),
            new GesturePattern("Frisbee throw", "POS_X", "POS_Y"),
            new GesturePattern("Slam dunk",    "POS_Z", "POS_X", "NEG_Z"),
        };

        public Form1()
        {
            InitializeComponent();

            detector.Center = COUNTS_CENTER;
            detector.CountsPerG = COUNTS_PER_G;

            // Tune these against your recorded gestures (see SegmentEvaluated output in the Debug window).
            //detector.StartG = 1.0f;
            //detector.EndG = 0.4f;
            //detector.MinImpulse = 1.5f;
            //detector.DominanceRatio = 1.8f;

            detector.Detected += OnDirectionDetected;
            detector.SegmentEvaluated += rep => Debug.WriteLine(rep.ToString());
        }

        private void Form1_Load(object sender, EventArgs e)
        {
            baseTitle = this.Text;

            comboBoxCOMPorts.Items.Clear();
            comboBoxCOMPorts.Items.AddRange(SerialPort.GetPortNames());
            if (comboBoxCOMPorts.Items.Count == 0)
            {
                comboBoxCOMPorts.Text = "No COM ports!";
            }
            else
            {
                comboBoxCOMPorts.SelectedIndex = 0;
            }

            buttonConnectSerial.Text = "Connect Serial";

            myTimer.Interval = 20;   // UI refresh only; detection is sample-count based
            myTimer.Tick += UpdateDataStream;
            myTimer.Start();
        }

        // ------------------------------------------------------------------
        //  UI tick: drain serial queue, feed detector, refresh readouts
        // ------------------------------------------------------------------

        private void UpdateDataStream(object sender, EventArgs e)
        {
            if (serialPort_MSP430.IsOpen)
            {
                textBox_CurrentState.Text = serialPort_MSP430.BytesToRead.ToString();
            }
            textBox_DataQSize.Text = dataQueue.Count.ToString();

            var rawText = new StringBuilder();
            int value;
            while (dataQueue.TryDequeue(out value))
            {
                if (rawText.Length < 200) rawText.Append(value).Append(", ");
                processDataQueue(value);
            }
            if (rawText.Length > 0) AppendRawText(rawText.ToString());

            textBox_gesturebuffercount.Text = string.Join(", ", finalizedGestures);

            if (haveSample)
            {
                textBox_Ax.Text = "Raw: " + lastAx;
                textBox_Ay.Text = "Raw: " + lastAy;
                textBox_Az.Text = "Raw: " + lastAz;
                textBox_Orientation.Text = DetermineOrientation();
            }

            if (rateWatch.ElapsedMilliseconds >= 1000)
            {
                double hz = sampleCount * 1000.0 / rateWatch.ElapsedMilliseconds;
                sampleCount = 0;
                rateWatch.Restart();
                this.Text = serialPort_MSP430.IsOpen ? string.Format("{0} ({1:F0} Hz)", baseTitle, hz) : baseTitle;
            }
        }

        // Unbounded text growth was slowing the UI thread, so cap it.
        private void AppendRawText(string s)
        {
            textBox_Data.AppendText(s);
            if (textBox_Data.TextLength > MAX_RAW_TEXT)
                textBox_Data.Text = textBox_Data.Text.Substring(textBox_Data.TextLength - MAX_RAW_TEXT / 2);
        }

        // ------------------------------------------------------------------
        //  Serial
        // ------------------------------------------------------------------

        private void comboBoxCOMPorts_SelectedIndexChanged(object sender, EventArgs e)
        {
            if (comboBoxCOMPorts.SelectedItem != null)
            {
                serialPort_MSP430.PortName = comboBoxCOMPorts.SelectedItem.ToString();
            }
        }

        private void buttonConnectSerial_Click(object sender, EventArgs e)
        {
            try
            {
                if (!serialPort_MSP430.IsOpen)
                {
                    ResetRuntimeState();

                    serialPort_MSP430.Open();
                    serialPort_MSP430.Write(new byte[] { (byte)'(' }, 0, 1);

                    buttonConnectSerial.Text = "Disconnect Serial";
                    comboBoxCOMPorts.Enabled = false;
                    capturing = true;   // detector learns gravity from the first samples; keep the board still briefly
                }
                else
                {
                    capturing = false;
                    serialPort_MSP430.Write(new byte[] { (byte)')' }, 0, 1);
                    serialPort_MSP430.Close();

                    buttonConnectSerial.Text = "Connect Serial";
                    comboBoxCOMPorts.Enabled = true;
                    this.Text = baseTitle;
                }
            }
            catch (Exception ex)
            {
                MessageBox.Show("Error: " + ex.Message);

                if (serialPort_MSP430.IsOpen)
                {
                    buttonConnectSerial.Text = "Disconnect Serial";
                    comboBoxCOMPorts.Enabled = false;
                }
                else
                {
                    capturing = false;
                    buttonConnectSerial.Text = "Connect Serial";
                    comboBoxCOMPorts.Enabled = true;
                }
            }
        }

        // Runs on a serial thread: only read and enqueue, nothing else.
        private void serialPort_MSP430_DataReceived(object sender, SerialDataReceivedEventArgs e)
        {
            try
            {
                int n = serialPort_MSP430.BytesToRead;
                if (n <= 0) return;

                byte[] buf = new byte[n];
                int read = serialPort_MSP430.Read(buf, 0, n);
                for (int i = 0; i < read; i++) dataQueue.Enqueue(buf[i]);
            }
            catch (InvalidOperationException) { }   // port closed mid-read
            catch (IOException) { }                 // device unplugged
        }

        // Frame format: 255, Ax, Ay, Az. A sync byte mid-frame drops the partial frame and resyncs.
        // NOTE: the sensor must never send 255 as data (clamp to 254 in the MSP430 firmware).
        private void processDataQueue(int value)
        {
            if (value == SYNC_BYTE)
            {
                nextDataStream = DataStream.Ax;
                return;
            }

            switch (nextDataStream)
            {
                case DataStream.Ax:
                    rawAx = value;
                    nextDataStream = DataStream.Ay;
                    break;

                case DataStream.Ay:
                    rawAy = value;
                    nextDataStream = DataStream.Az;
                    break;

                case DataStream.Az:
                    rawAz = value;
                    nextDataStream = DataStream.LEAD;
                    HandleSample(rawAx, rawAy, rawAz);
                    break;
            }
        }

        // ------------------------------------------------------------------
        //  One complete accelerometer sample
        // ------------------------------------------------------------------

        private void HandleSample(int ax, int ay, int az)
        {
            if (!capturing) return;

            sampleCount++;
            lastAx = ax; lastAy = ay; lastAz = az;
            haveSample = true;

            // <-- hook your gesture-recording code here (raw ax, ay, az) -->

            UpdateWindowStats(ax, ay, az);

            detector.Feed(ax, ay, az);

            // Sequence timeout, measured in samples.
            if (finalizedGestures.Count > 0)
            {
                samplesSinceGesture++;
                if (samplesSinceGesture >= SAMPLE_RATE_HZ * SEQUENCE_TIMEOUT_MS / 1000)
                    identifyGesture();
            }
        }

        private void OnDirectionDetected(Dir d)
        {
            if (finalizedGestures.Count == 0)
                textBox_AssessedGesture.Text = "";

            finalizedGestures.Add(DirLabel(d));
            samplesSinceGesture = 0;
        }

        // ------------------------------------------------------------------
        //  Sequence matching
        // ------------------------------------------------------------------

        private void identifyGesture()
        {
            textBox_AssessedGesture.Text = MatchGesture(finalizedGestures);
            finalizedGestures.Clear();
            samplesSinceGesture = 0;
        }

        private string MatchGesture(List<string> observed)
        {
            // Collapse consecutive repeats (a double-triggered direction shouldn't break a match).
            var seq = new List<string>();
            foreach (string s in observed)
                if (seq.Count == 0 || seq[seq.Count - 1] != s) seq.Add(s);

            string bestName = null;
            int bestDist = int.MaxValue;
            bool tie = false;

            foreach (GesturePattern p in patterns)
            {
                // Short patterns must match exactly; 3+ step patterns tolerate one glitch.
                int allowed = p.Steps.Length >= 3 ? 1 : 0;
                int d = EditDistance(seq, p.Steps);
                if (d > allowed) continue;

                if (d < bestDist) { bestDist = d; bestName = p.Name; tie = false; }
                else if (d == bestDist) { tie = true; }
            }

            return (bestName == null || tie) ? "unknown move" : bestName;
        }

        private static int EditDistance(IList<string> a, IList<string> b)
        {
            var dp = new int[a.Count + 1, b.Count + 1];
            for (int i = 0; i <= a.Count; i++) dp[i, 0] = i;
            for (int j = 0; j <= b.Count; j++) dp[0, j] = j;

            for (int i = 1; i <= a.Count; i++)
            {
                for (int j = 1; j <= b.Count; j++)
                {
                    int cost = a[i - 1] == b[j - 1] ? 0 : 1;
                    dp[i, j] = Math.Min(Math.Min(dp[i - 1, j] + 1, dp[i, j - 1] + 1), dp[i - 1, j - 1] + cost);
                }
            }
            return dp[a.Count, b.Count];
        }

        private static string DirLabel(Dir d)
        {
            switch (d)
            {
                case Dir.PosX: return "POS_X";
                case Dir.NegX: return "NEG_X";
                case Dir.PosY: return "POS_Y";
                case Dir.NegY: return "NEG_Y";
                case Dir.PosZ: return "POS_Z";
                case Dir.NegZ: return "NEG_Z";
                default: return "NONE";
            }
        }

        // ------------------------------------------------------------------
        //  Display helpers
        // ------------------------------------------------------------------

        // Uses the detector's gravity estimate: the axis with the largest pull wins.
        // Labels are kept exactly as in your original code. Note that X and Y are labeled
        // opposite to Z (a high X reading = "NEG_X is facing up", a high Z reading = "POS_Z is facing up").
        // If that wasn't intentional, swap the labels below.
        private string DetermineOrientation()
        {
            float gx, gy, gz;
            if (!detector.TryGetGravity(out gx, out gy, out gz)) return "UNKNOWN";

            float ax = Math.Abs(gx), ay = Math.Abs(gy), az = Math.Abs(gz);
            if (Math.Max(ax, Math.Max(ay, az)) < 0.6f) return "UNKNOWN";   // tilted or in free fall

            if (ax >= ay && ax >= az) return gx > 0 ? "X+" : "X-";
            if (ay >= ax && ay >= az) return gy > 0 ? "Y-" : "Y+";
            return gz > 0 ? "Z+" : "Z-";
        }

        private void UpdateWindowStats(int ax, int ay, int az)
        {
            if (statCount == 0)
            {
                minX = maxX = ax; minY = maxY = ay; minZ = maxZ = az;
                sumX = sumY = sumZ = 0;
            }

            minX = Math.Min(minX, ax); maxX = Math.Max(maxX, ax);
            minY = Math.Min(minY, ay); maxY = Math.Max(maxY, ay);
            minZ = Math.Min(minZ, az); maxZ = Math.Max(maxZ, az);
            sumX += ax; sumY += ay; sumZ += az;

            if (++statCount < STATS_WINDOW) return;

            textBox_Minx100.Text = ToG(minX);
            textBox_Maxx100.Text = ToG(maxX);
            textBox_Miny100.Text = ToG(minY);
            textBox_Maxy100.Text = ToG(maxY);
            textBox_Minz100.Text = ToG(minZ);
            textBox_Maxz100.Text = ToG(maxZ);

            double mx = (sumX / (double)statCount - COUNTS_CENTER) / COUNTS_PER_G;
            double my = (sumY / (double)statCount - COUNTS_CENTER) / COUNTS_PER_G;
            double mz = (sumZ / (double)statCount - COUNTS_CENTER) / COUNTS_PER_G;
            textBox_TotalAcc.Text = Math.Sqrt(mx * mx + my * my + mz * mz).ToString("F2");

            statCount = 0;
        }

        private static string ToG(double counts)
        {
            return ((counts - COUNTS_CENTER) / COUNTS_PER_G).ToString("F2");
        }

        // ------------------------------------------------------------------
        //  Reset / shutdown
        // ------------------------------------------------------------------

        private void ResetRuntimeState()
        {
            int discard;
            while (dataQueue.TryDequeue(out discard)) { }

            nextDataStream = DataStream.LEAD;
            detector.Reset();
            finalizedGestures.Clear();
            samplesSinceGesture = 0;
            statCount = 0;
            haveSample = false;
            sampleCount = 0;
            rateWatch.Restart();
        }

        private void button_reset_Click(object sender, EventArgs e)
        {
            // Re-learns gravity too, so hold the board still for a moment after pressing this.
            detector.Reset();
            finalizedGestures.Clear();
            samplesSinceGesture = 0;
            textBox_AssessedGesture.Text = "";
        }

        private void Form1_FormClosing(object sender, FormClosingEventArgs e)
        {
            myTimer.Stop();
            capturing = false;

            try
            {
                if (serialPort_MSP430.IsOpen)
                {
                    serialPort_MSP430.DataReceived -= serialPort_MSP430_DataReceived;
                    serialPort_MSP430.Write(new byte[] { (byte)'z' }, 0, 1);
                    serialPort_MSP430.Close();
                }
            }
            catch (Exception ex)
            {
                Debug.WriteLine("Error closing form: " + ex.Message);
            }
        }
    }

    // ======================================================================
    //  Direction detection
    // ======================================================================

    public enum Dir { None, PosX, NegX, PosY, NegY, PosZ, NegZ }

    /// <summary>Diagnostics for one evaluated segment. Use this while tuning.</summary>
    public class SegmentReport
    {
        public Dir Result;
        public string Reason;
        public int Samples;
        public float PeakG;
        public float SumX, SumY, SumZ;

        public override string ToString()
        {
            return string.Format("{0,-5} | {1,-20} | n={2,2} peak={3:F2}g | sum=({4:F2}, {5:F2}, {6:F2}) g*samples",
                Result, Reason, Samples, PeakG, SumX, SumY, SumZ);
        }
    }

    /// <summary>
    /// Segment-based direction detector. All timing is in SAMPLES, not milliseconds,
    /// so UI timer jitter and serial batching don't affect it.
    /// </summary>
    public class DirectionDetector
    {
        // ---- sensor scaling ----
        public float Center = 127f;
        public float CountsPerG = 25f;

        // ---- tuning (samples: at 100 Hz, 4 samples = 40 ms) ----
        public int WarmupSamples = 10;            // samples averaged to learn initial gravity
        public float GravityAlpha = 0.02f;        // slow gravity tracker (only runs when idle)
        public float StartG = 0.54f;               // linear accel needed to begin a segment
        public float EndG = 0.15f;                 // below this counts as "quiet"
        public int EndQuietSamples = 4;           // consecutive quiet samples that end a segment
        public int MinSamples = 3;                // segments shorter than this are ignored (min 3)
        public int MaxSamples = 60;               // segment cap (board was probably re-oriented)
        public float ReboundGuardG = 0.15f;        // lead axis reversing past this = rebound
        public float MinImpulse = 0.77f;           // g*samples needed in the first lobe
        public float DominanceRatio = 2.0f;       // winner must beat runner-up by this factor
        public int RefractorySamples = 10;        // dead time after every segment
        public int OppositeSuppressSamples = 40;  // swallow an opposite-direction hit this soon after a gesture

        public event Action<Dir> Detected;
        public event Action<SegmentReport> SegmentEvaluated;

        private readonly float[] _grav = new float[3];
        private readonly float[] _warmSum = new float[3];
        private int _warmCount;
        private bool _warmupDone;

        private readonly List<float[]> _seg = new List<float[]>();
        private bool _inSeg;
        private int _quiet, _refractory, _oppositeTimer;
        private float _peak;
        private Dir _last = Dir.None;

        public bool HasGravity { get { return _warmupDone; } }

        /// <summary>Current gravity estimate in g (center-subtracted). False during warmup.</summary>
        public bool TryGetGravity(out float x, out float y, out float z)
        {
            x = _grav[0]; y = _grav[1]; z = _grav[2];
            return _warmupDone;
        }

        /// <summary>Forget everything and re-learn gravity. Keep the board still for WarmupSamples samples.</summary>
        public void Reset()
        {
            _warmupDone = false;
            _warmCount = 0;
            Array.Clear(_warmSum, 0, 3);
            Array.Clear(_grav, 0, 3);
            _seg.Clear();
            _inSeg = false;
            _quiet = _refractory = _oppositeTimer = 0;
            _peak = 0f;
            _last = Dir.None;
        }

        public void Feed(int rawX, int rawY, int rawZ)
        {
            float gx = (rawX - Center) / CountsPerG;
            float gy = (rawY - Center) / CountsPerG;
            float gz = (rawZ - Center) / 50;

            // Learn initial gravity from a short average instead of trusting one sample.
            if (!_warmupDone)
            {
                _warmSum[0] += gx; _warmSum[1] += gy; _warmSum[2] += gz;
                _warmCount++;
                if (_warmCount >= Math.Max(1, WarmupSamples))
                {
                    for (int i = 0; i < 3; i++) _grav[i] = _warmSum[i] / _warmCount;
                    _warmupDone = true;
                }
                return;
            }

            float lx = gx - _grav[0];
            float ly = gy - _grav[1];
            float lz = gz - _grav[2];
            float mag = (float)Math.Sqrt(lx * lx + ly * ly + lz * lz);

            if (_refractory > 0) _refractory--;
            if (_oppositeTimer > 0) _oppositeTimer--;

            if (!_inSeg)
            {
                if (_refractory == 0 && mag > StartG)
                {
                    _inSeg = true;
                    _quiet = 0;
                    _peak = mag;
                    _seg.Clear();
                    _seg.Add(new[] { lx, ly, lz });       // keep the trigger sample
                }
                else if (mag < StartG)
                {
                    TrackGravity(gx, gy, gz);             // only learn gravity when idle and calm
                }
                return;
            }

            _seg.Add(new[] { lx, ly, lz });
            if (mag > _peak) _peak = mag;
            _quiet = mag < EndG ? _quiet + 1 : 0;

            if (_quiet >= EndQuietSamples)
            {
                Finish(null);
            }
            else if (_seg.Count >= MaxSamples)
            {
                // Never settled: board probably ended in a new orientation.
                // Classify what we have (only the first lobe matters) and re-learn gravity from now.
                Finish(new[] { gx, gy, gz });
            }
        }

        private void TrackGravity(float gx, float gy, float gz)
        {
            _grav[0] += GravityAlpha * (gx - _grav[0]);
            _grav[1] += GravityAlpha * (gy - _grav[1]);
            _grav[2] += GravityAlpha * (gz - _grav[2]);
        }

        private void Finish(float[] relearnG)
        {
            _inSeg = false;
            _refractory = RefractorySamples;

            SegmentReport rep = Classify();

            // Re-seed gravity so a new resting orientation doesn't look like motion.
            if (relearnG != null)
            {
                for (int a = 0; a < 3; a++) _grav[a] = relearnG[a];
            }
            else
            {
                int n = Math.Min(EndQuietSamples, _seg.Count);
                if (n > 0)
                {
                    for (int a = 0; a < 3; a++)
                    {
                        float m = 0f;
                        for (int i = _seg.Count - n; i < _seg.Count; i++) m += _seg[i][a];
                        _grav[a] += m / n;
                    }
                }
            }

            // Swallow the deceleration pulse that can follow a real gesture.
            if (rep.Result != Dir.None && _oppositeTimer > 0 && rep.Result == Opposite(_last))
            {
                rep.Result = Dir.None;
                rep.Reason = "suppressed (rebound)";
            }

            var handler = SegmentEvaluated;
            if (handler != null) handler(rep);

            if (rep.Result == Dir.None) return;

            _last = rep.Result;
            _oppositeTimer = OppositeSuppressSamples;
            var det = Detected;
            if (det != null) det(rep.Result);
        }

        private SegmentReport Classify()
        {
            var rep = new SegmentReport { Result = Dir.None, Samples = _seg.Count, PeakG = _peak };

            if (_seg.Count < Math.Max(3, MinSamples))
            {
                rep.Reason = "too short";
                return rep;
            }

            // Integrate only the first lobe (the acceleration phase); stop when the lead axis reverses.
            var sum = new float[3];
            int lead = -1;
            for (int i = 0; i < _seg.Count; i++)
            {
                float[] s = _seg[i];
                if (lead >= 0 && s[lead] * sum[lead] < 0 && Math.Abs(s[lead]) > ReboundGuardG)
                    break;
                for (int a = 0; a < 3; a++) sum[a] += s[a];
                if (i == 2) lead = ArgMaxAbs(sum);        // lock lead axis after 3 samples
            }

            rep.SumX = sum[0]; rep.SumY = sum[1]; rep.SumZ = sum[2];

            int best = ArgMaxAbs(sum);
            float top = Math.Abs(sum[best]);
            float second = 0f;
            for (int a = 0; a < 3; a++)
                if (a != best) second = Math.Max(second, Math.Abs(sum[a]));

            if (top < MinImpulse) { rep.Reason = "too weak"; return rep; }
            if (top < DominanceRatio * second) { rep.Reason = "ambiguous axis"; return rep; }

            bool pos = sum[best] > 0;
            rep.Result = best == 0 ? (pos ? Dir.PosX : Dir.NegX)
                       : best == 1 ? (pos ? Dir.PosY : Dir.NegY)
                                   : (pos ? Dir.PosZ : Dir.NegZ);
            rep.Reason = "ok";
            return rep;
        }

        private static int ArgMaxAbs(float[] v)
        {
            int b = 0;
            for (int i = 1; i < 3; i++)
                if (Math.Abs(v[i]) > Math.Abs(v[b])) b = i;
            return b;
        }

        private static Dir Opposite(Dir d)
        {
            switch (d)
            {
                case Dir.PosX: return Dir.NegX;
                case Dir.NegX: return Dir.PosX;
                case Dir.PosY: return Dir.NegY;
                case Dir.NegY: return Dir.PosY;
                case Dir.PosZ: return Dir.NegZ;
                case Dir.NegZ: return Dir.PosZ;
                default: return Dir.None;
            }
        }
    }

    
}