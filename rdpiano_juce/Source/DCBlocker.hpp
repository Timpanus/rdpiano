#pragma once
#include <array>
#include <cmath>
#include <stdexcept>

// See "Digital DC blocker filters", Klaus Tittelbach-Helmrich
// https://doi.org/10.1515/freq-2020-0177

template<typename T>
class DCBlocker {
public:
    DCBlocker(T Fs_Hz, T CornerFreq_Hz, int Order = 1) noexcept(false)
        : Fs(Fs_Hz), Fc(CornerFreq_Hz), Order(Order) {
        ValidateOrder();
        CalculateCoefficients();
        SetProcessingFunction();
        Reset();
    }

    void Reset(T NewFs_Hz = T(0), T NewFc_Hz = T(0), int NewOrder = -1) noexcept(false) {
        if (NewFs_Hz > T(0)) Fs = NewFs_Hz;
        if (NewFc_Hz > T(0)) Fc = NewFc_Hz;
        if (NewOrder > 0) {
            Order = NewOrder;
            ValidateOrder();
        }
        
        CalculateCoefficients();
        SetProcessingFunction();
        std::fill(State.begin(), State.end(), T(0));
    }

    void Process(T* y, const T* x, int N) noexcept {
        (this->*ProcessFunction)(y, x, N);
    }

private:
    T Fs;
    T Fc;
    int Order;
    
    std::array<T, 4> b = {};    // Feedforward coefficients (b0, b1, b2, b3)
    std::array<T, 4> a = {};    // Feedback coefficients (a1, a2, a3) - a[0] unused
    std::array<T, 3> State = {}; // Filter state (z^-1, z^-2, z^-3)
    
    using ProcessFuncPtr = void (DCBlocker::*)(T*, const T*, int) noexcept;
    ProcessFuncPtr ProcessFunction = nullptr;

    void ValidateOrder() const noexcept(false) {
        if (Order < 1 || Order > 3) {
            throw std::invalid_argument("Order must be 1, 2, or 3");
        }
    }

    void SetProcessingFunction() noexcept {
        switch (Order) {
            case 1: ProcessFunction = &DCBlocker::ProcessOrder1; break;
            case 2: ProcessFunction = &DCBlocker::ProcessOrder2; break;
            case 3: ProcessFunction = &DCBlocker::ProcessOrder3; break;
        }
    }

    void CalculateCoefficients() noexcept {
        std::fill(b.begin(), b.end(), T(0));
        std::fill(a.begin(), a.end(), T(0));
        
        const T w = T(2) * T(3.14159265358979323846) * Fc / Fs;
        
        switch (Order) {
            case 1: Calculate1stOrder(w); break;
            case 2: Calculate2ndOrder(w); break;
            case 3: Calculate3rdOrder(w); break;
        }
    }

    void Calculate1stOrder(const T w) noexcept {
        // First-order: w = 2*pi*fc/Fs
        // omega = 2*atan(w/(2-w))
        // a1 = 1 - omega
        // b0 = +(1 - 0.5*omega)
        // b1 = -(1 - 0.5*omega)
        
        const T omega = T(2.0) * std::atan(w / (T(2.0) - w));
        const T halfOmega = T(0.5) * omega;
        const T oneMinusHalfOmega = T(1.0) - halfOmega;
        
        b[0] = oneMinusHalfOmega;
        b[1] = -oneMinusHalfOmega;
        a[1] = -(T(1.0) - omega);  // Store negative for Direct Form II
    }

    void Calculate2ndOrder(const T w) noexcept {
        // Second-order:
        // c = -(w^2)/(4 - sqrt(8)*w)
        // omega = 2*acos(0.5*(c + sqrt(c^2 + 4)))
        // sqrtHalfOmega = sqrt(0.5)*omega
        
        const T c = -(w * w) / (T(4.0) - std::sqrt(T(8.0)) * w);
        const T omega = T(2.0) * std::acos(T(0.5) * (c + std::sqrt(c * c + T(4.0))));
        const T sqrtHalfOmega = std::sqrt(T(0.5)) * omega;
        
        const T oneMinusSqrtHalfOmega = T(1.0) - sqrtHalfOmega;
        const T onePlusSqrtHalfOmega = T(1.0) + sqrtHalfOmega;
        
        b[0] = oneMinusSqrtHalfOmega;
        b[1] = -T(2.0) * oneMinusSqrtHalfOmega;
        b[2] = oneMinusSqrtHalfOmega;
        a[1] = -(T(3.0) - onePlusSqrtHalfOmega * onePlusSqrtHalfOmega);
		a[2] = oneMinusSqrtHalfOmega * oneMinusSqrtHalfOmega;
    }

    void Calculate3rdOrder(const T w) noexcept {
        // Third-order (using omega approximation = w)
        const T omega = w;
        const T oneMinusOmega = T(1.0) - omega;
        const T oneMinusOmegaSq = oneMinusOmega * oneMinusOmega;
        const T twoMinusOmega = T(2.0) - omega;
        
        b[0] = oneMinusOmega;
        b[1] = -T(3.0) * oneMinusOmega;
        b[2] = T(3.0) * oneMinusOmega;
        b[3] = -oneMinusOmega;
        a[1] = -((T(6.0) - T(7.0) * omega) / twoMinusOmega);
        a[2] = ((T(6.0) + omega) / twoMinusOmega) * oneMinusOmegaSq; // Note: positive
        a[3] = -oneMinusOmegaSq;
    }

	 void ProcessOrder1(T* y, const T* x, int N) noexcept {
		 for(int n = 0; n < N; n++) {
			const T y_ = b[0] * x[n] + State[0];
			State[0] = b[1] * x[n] - a[1] * y_;
			y[n] = y_;
		}
	}

	void ProcessOrder2(T* y, const T* x, int N) noexcept {
		for (int n = 0; n < N; n++) {
			const T y_ = b[0] * x[n] + State[0];
			State[0] = b[1] * x[n] - a[1] * y_ + State[1];
			State[1] = b[2] * x[n] - a[2] * y_;
			y[n] = y_;
		}
	}

	void ProcessOrder3(T* y, const T* x, int N) noexcept {
		for(int n = 0; n < N; n++) {
			const T y_ = b[0] * x[n] + State[0];
			State[0] = b[1] * x[n] - a[1] * y_ + State[1];
			State[1] = b[2] * x[n] - a[2] * y_ + State[2];
			State[2] = b[3] * x[n] - a[3] * y_;
			y[n] = y_;
		}
	}
};
