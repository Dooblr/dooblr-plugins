#pragma once

#include <array>
#include <cmath>
#include <complex>

namespace dooblr303::dsp
{
    /** The 4-pole diode / transistor ladder VCF (Q13..Q18 on the main board), as a linear state-space
        model solved with the trapezoidal rule (zero-delay feedback), plus a tanh at the ladder input.

        States: v0..v3 are the four capacitor voltages (v0 = bottom cap, v3 = output), h is the
        coupling high-pass in the resonance feedback path (1 uF coupling, set to 20 Hz: the
        exact source impedance is not legible on the schematic; 20 Hz keeps the bass in the loop like
        the original while letting resonance still ring down to about 150 Hz).

        Coupled303 (the default): each diode pair feeds its cap from below and is loaded by the
        stage above, so the stages interact (a coupled RC ladder), and the bottom cap is 0.018 uF
        against 0.033 uF for the other three, so stage 0 is 0.033 / 0.018 = 1.83x faster:
            dv0 = w r0 [ (u - v0) - (v0 - v1) ]
            dv1 = w    [ (v0 - v1) - (v1 - v2) ]
            dv2 = w    [ (v1 - v2) - (v2 - v3) ]
            dv3 = w    [ (v2 - v3) ]
            dh  = wh   [ v3 - h ]
            u   = x - k (v3 - h)
        IdealFourPole: four buffered, equal one-pole stages (dv_i = w (v_{i-1} - v_i)), the textbook
        transistor ladder, kept for the tests that compare the two.

        The cutoff passed to setCutoff is the frequency where the open loop phase reaches -180 deg,
        which is where the filter resonates and where it self-oscillates. Bilinear prewarping is done
        at that frequency, so it is exact at every sample rate. */
    class Ladder
    {
    public:
        enum class Topology { Coupled303, IdealFourPole };
        static constexpr int N = 5;
        static constexpr double bottomCapRatio = 0.033 / 0.018;

        void setTopology (Topology t) noexcept { topology = t; }
        Topology getTopology() const noexcept { return topology; }

        void setSampleRate (double sr) noexcept { fs = sr; }
        double getSampleRate() const noexcept { return fs; }
        void setFeedbackHighpassHz (double hz) noexcept { hpHz = hz; }
        void reset() noexcept { s.fill (0.0); uPrev = 0.0; xPrev = 0.0; }

        /** One output sample. cutoffHz: resonant frequency; k: loop gain (criticalGain() is the
            linear self-oscillation threshold without the high-pass); drive: input tanh gain (> 0). */
        double process (double x, double cutoffHz, double k, double drive) noexcept
        {
            const double T = 1.0 / fs;
            const double fc = std::fmin (cutoffHz, 0.45 * fs);
            const double w180 = 2.0 / T * std::tan (pi * fc * T);   // prewarped resonant frequency
            const double w = w180 / phase180Ratio (topology);
            const double wh = 2.0 / T * std::tan (pi * std::fmin (hpHz, 0.45 * fs) * T);

            double Ao[N][N] {}, b[N] {};
            buildOpenLoop (topology, w, wh, Ao, b);
            const double h2 = 0.5 * T;

            // Closed-loop prediction (linear): A_c = A_o - k b c^T, c^T s = v3 - h.
            double M[N][N], rhs[N];
            for (int i = 0; i < N; ++i)
            {
                double acc = 0.0;
                for (int j = 0; j < N; ++j)
                {
                    const double c = (j == 3 ? 1.0 : (j == 4 ? -1.0 : 0.0));
                    const double ac = Ao[i][j] - k * b[i] * c;
                    M[i][j] = (i == j ? 1.0 : 0.0) - h2 * ac;
                    acc += ((i == j ? 1.0 : 0.0) + h2 * ac) * s[(size_t) j];
                }
                rhs[i] = acc + h2 * b[i] * (xPrev + x);
            }
            double pred[N];
            solve (M, rhs, pred);

            // Nonlinear input stage: tanh on the summed input, then the open-loop step driven by it.
            const double uLin = x - k * (pred[3] - pred[4]);
            const double u = std::tanh (drive * uLin) / drive;

            for (int i = 0; i < N; ++i)
            {
                double acc = 0.0;
                for (int j = 0; j < N; ++j)
                {
                    M[i][j] = (i == j ? 1.0 : 0.0) - h2 * Ao[i][j];
                    acc += ((i == j ? 1.0 : 0.0) + h2 * Ao[i][j]) * s[(size_t) j];
                }
                rhs[i] = acc + h2 * b[i] * (uPrev + u);
            }
            double next[N];
            solve (M, rhs, next);
            for (int i = 0; i < N; ++i)
                s[(size_t) i] = std::isfinite (next[i]) ? next[i] : 0.0;

            uPrev = u;
            xPrev = x;
            return s[3];
        }

        // ------------------------------------------------------------------ analysis (no state)

        /** Open-loop (k = 0, no high-pass) transfer of the 4 stages at w / w_unit (analog). */
        static std::complex<double> openLoop (Topology t, double wNorm) noexcept
        {
            using C = std::complex<double>;
            const C jw (0.0, wNorm);
            if (t == Topology::IdealFourPole)
            {
                const C p = 1.0 / (1.0 + jw);
                return p * p * p * p;
            }
            // Solve (jw I - A) v = b for the coupled ladder with w = 1.
            const double r0 = bottomCapRatio;
            C a[4][4] {
                { jw + 2.0 * r0, -r0,      0.0,      0.0 },
                { -1.0,          jw + 2.0, -1.0,     0.0 },
                { 0.0,           -1.0,     jw + 2.0, -1.0 },
                { 0.0,           0.0,      -1.0,     jw + 1.0 } };
            C r[4] { r0, 0.0, 0.0, 0.0 };
            for (int col = 0; col < 4; ++col)
                for (int row = col + 1; row < 4; ++row)
                {
                    const C f = a[row][col] / a[col][col];
                    for (int j = col; j < 4; ++j) a[row][j] -= f * a[col][j];
                    r[row] -= f * r[col];
                }
            C v[4];
            for (int i = 3; i >= 0; --i)
            {
                C acc = r[i];
                for (int j = i + 1; j < 4; ++j) acc -= a[i][j] * v[j];
                v[i] = acc / a[i][i];
            }
            return v[3];
        }

        /** w180 / w_unit: where the open-loop phase reaches -180 deg. 1 for the ideal ladder. */
        static double phase180Ratio (Topology t) noexcept
        {
            static const double coupled = findPhase180 (Topology::Coupled303);
            return t == Topology::IdealFourPole ? 1.0 : coupled;
        }

        /** Loop gain at which the linear filter (without the high-pass) self-oscillates. */
        static double criticalGain (Topology t) noexcept
        {
            static const double coupled = 1.0 / std::abs (openLoop (Topology::Coupled303, phase180Ratio (Topology::Coupled303)));
            static const double ideal = 1.0 / std::abs (openLoop (Topology::IdealFourPole, 1.0));
            return t == Topology::IdealFourPole ? ideal : coupled;
        }

    private:
        static constexpr double pi = 3.14159265358979323846;

        static double unwrappedPhase (Topology t, double wNorm) noexcept
        {
            // Every pole is real and in the left half plane, so the phase is a sum of -atan terms;
            // walk from DC on a fine log grid and unwrap.
            double phase = 0.0, last = 0.0;
            for (double wn = 1.0e-4; wn <= wNorm; wn *= 1.002)
            {
                const double p = std::arg (openLoop (t, wn));
                double d = p - last;
                while (d > pi) d -= 2.0 * pi;
                while (d < -pi) d += 2.0 * pi;
                phase += d;
                last = p;
            }
            double d = std::arg (openLoop (t, wNorm)) - last;
            while (d > pi) d -= 2.0 * pi;
            while (d < -pi) d += 2.0 * pi;
            return phase + d;
        }

        static double findPhase180 (Topology t) noexcept
        {
            double lo = 1.0e-3, hi = 100.0;
            for (int i = 0; i < 60; ++i)
            {
                const double mid = std::sqrt (lo * hi);
                if (unwrappedPhase (t, mid) > -pi) lo = mid; else hi = mid;
            }
            return std::sqrt (lo * hi);
        }

        static void buildOpenLoop (Topology t, double w, double wh, double (&A)[N][N], double (&b)[N]) noexcept
        {
            if (t == Topology::IdealFourPole)
            {
                A[0][0] = -w;                          b[0] = w;
                A[1][0] = w;  A[1][1] = -w;
                A[2][1] = w;  A[2][2] = -w;
                A[3][2] = w;  A[3][3] = -w;
            }
            else
            {
                const double w0 = w * bottomCapRatio;
                A[0][0] = -2.0 * w0; A[0][1] = w0;                b[0] = w0;
                A[1][0] = w; A[1][1] = -2.0 * w; A[1][2] = w;
                A[2][1] = w; A[2][2] = -2.0 * w; A[2][3] = w;
                A[3][2] = w; A[3][3] = -w;
            }
            A[4][3] = wh; A[4][4] = -wh;
        }

        static void solve (double (&M)[N][N], double (&r)[N], double (&out)[N]) noexcept
        {
            // Gaussian elimination; the matrix is diagonally dominant (I - T/2 A with A stable),
            // so no pivoting is needed.
            for (int col = 0; col < N; ++col)
            {
                const double inv = 1.0 / M[col][col];
                for (int row = col + 1; row < N; ++row)
                {
                    const double f = M[row][col] * inv;
                    if (f == 0.0) continue;
                    for (int j = col; j < N; ++j) M[row][j] -= f * M[col][j];
                    r[row] -= f * r[col];
                }
            }
            for (int i = N - 1; i >= 0; --i)
            {
                double acc = r[i];
                for (int j = i + 1; j < N; ++j) acc -= M[i][j] * out[j];
                out[i] = acc / M[i][i];
            }
        }

        Topology topology = Topology::Coupled303;
        double fs = 96000.0, hpHz = 20.0;
        std::array<double, N> s {};
        double uPrev = 0.0, xPrev = 0.0;
    };
}
