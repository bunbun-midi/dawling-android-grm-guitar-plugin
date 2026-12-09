// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Anthony Charretier
//
// engine.hpp
//
// Real-time guitar engine (no JUCE inside, so that it can be tested and rendered offline).
//
// The split that makes a GRM guitar playable in real time:
//   - the GRM networks are solved when something changes, never in the audio callback: their results are a
//     Model (strings at every fret, attack, palm, fingers, body, room) and a Performance (the guitar roll
//     turned into what the hands do);
//   - the audio callback only runs the strings: each string is a bank of modes pushing on the bridge;
//     the strings that nobody plays answer the others through the bridge (sympathetic strings).
// Its output is the force of the strings on the bridge (newtons, mono). The body and the room are impulse
// responses from their networks (Model::body_ir, Model::room_ir), applied by a convolution after it.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "amp/amp_rig.hpp"
#include "feedback.hpp"
#include "performance.hpp"
#include "voice.hpp"
#include "../constants/core.hpp"

namespace grmg
{

	// One object handed from a background thread to the audio thread without locks: the worker posts, the
	// audio thread takes the newest between two blocks, the worker frees what the audio thread let go.
	template <class T>
	class Mailbox
	{
	public:
		~Mailbox()
		{
			delete pending_.load();
			delete trash_.load();
			delete current_;
		}
		void post(T *p)
		{ // worker
			collect();
			delete pending_.exchange(p);
		}
		void collect() { delete trash_.exchange(nullptr); } // worker
		T *take()
		{ // audio thread
			if (trash_.load() == nullptr)
				if (T *p = pending_.exchange(nullptr))
				{
					trash_.store(current_);
					current_ = p;
				}
			return current_;
		}
		T *current() const { return current_; }

	private:
		std::atomic<T *> pending_{nullptr}, trash_{nullptr};
		T *current_ = nullptr;
	};

	class Engine
	{
	public:
		enum class MidiStrings
		{
			automatic,
			channel_per_string
		};
		MidiStrings midi_strings = MidiStrings::automatic;
		bool live_palm = false;
		double live_velocity_curve = 1.0;
		models::Voicing voicing; // the strings' two planes (set live from the sliders)

		std::array<std::atomic<int>, NUM_STRINGS> shown_fret{};
		std::array<std::atomic<float>, NUM_STRINGS> shown_level{};
		std::atomic<double> shown_beat{-1.0};

		void prepare(double sample_rate)
		{
			sr_ = sample_rate;
			for (auto &b : string_force_)
				b.assign(BLOCK, 0.0);
			total_.assign(BLOCK, 0.0);
			others_.assign(BLOCK, 0.0);
			mix_.assign(BLOCK, 0.0);
			for (auto &v : voices_)
				v.active = false;
			for (auto &v : fading_)
				v.active = false;
			for (auto &s : squeaks_)
				s.clear();
			for (auto &bq : pickup_filter_)
				bq = models::Biquad{};
			pickup_gain_ = {0.0f, 0.0f, 0.0f};
			pickup_target_gain_ = {0.0f, 0.0f, 0.0f};
			sym_set_ = false;
			for (auto &e : ebow_)
				e = Ebow();

			amp_proc_.prepare(sample_rate);

			feedback_proc_.prepare(sample_rate);
			fb_force_.fill(0.0);
		}

		void set_model(const Model *m)
		{
			if (m == model_)
				return;
			const Model *prev = model_;
			model_ = m;

			// one magnetic pickup: its coil, its cable and the volume pot, as the amplifier's input sees them
			if (model_ && model_->s.sensor == 1 && (!prev || !Model::same_pickups(prev->s, model_->s)))
			{
				models::Biquad bq = pickup_filter(model_->pickup, sr_);
				bq.z1 = single_filter_.z1;
				bq.z2 = single_filter_.z2;
				single_filter_ = bq;
			}
			if (model_ && model_->s.sensor == 3)
			{
				const bool pickups_changed = !prev || !Model::same_pickups(prev->s, model_->s);
				for (int k = 0; k < 3; ++k)
				{
					if (pickups_changed)
					{
						models::Biquad bq = pickup_filter(model_->pickup3[k], sr_);
						bq.z1 = pickup_filter_[k].z1;
						bq.z2 = pickup_filter_[k].z2;
						pickup_filter_[k] = bq;
					}
					pickup_target_gain_[k] = model_->pickup3_on[k] ? 1.0f : 0.0f;
				}
			}
			else
			{
				pickup_target_gain_ = {0.0f, 0.0f, 0.0f};
			}

			if (model_ && !sym_set_)
			{
				for (int i = 0; i < NUM_STRINGS; ++i)
					free_string(i, 0, 0.05);
				sym_set_ = true;
			}

			if (model_ && model_->amp_active)
				amp_proc_.set_model(model_->amp);

			if (model_)
			{
				feedback_proc_.set_model(model_->feedback);
			}
		}

		void set_performance(const Performance *p, bool carry = false)
		{
			if (p == perf_)
				return;
			pending_count_ = 0;
			if (carry && perf_ && expected_beat_ >= 0)
			{
				for (const auto &e : perf_->events)
				{
					if (e.type != models::EventType::damp || e.beat <= expected_beat_ || e.beat > expected_beat_ + CARRY_BEATS)
						continue;
					if (!voices_[(size_t)e.string].active || pending_count_ >= (int)pending_.size())
						continue;
					pending_[(size_t)pending_count_++] = {e, e.beat - expected_beat_};
				}
			}
			for (auto &s : squeaks_)
				s.clear();
			perf_ = p;
			relocate_ = true;
		}
		const Model *model() const { return model_; }
		const Performance *performance() const { return perf_; }

		void note_on(int midi, double velocity, int channel = 1)
		{
			if (!model_)
				return;
			int best = -1, best_score = 1 << 20;
			if (midi_strings == MidiStrings::channel_per_string && channel >= 1 && channel <= 6)
			{
				best = 6 - channel;
			}
			else
			{
				for (int i = NUM_STRINGS - 1; i >= 0; --i)
				{
					const int f = midi - model_->open_midi(i);
					if (f < 0 || f >= NUM_FRETS)
						continue;
					const bool busy = voices_[(size_t)i].active && voices_[(size_t)i].note >= 0;
					const int score = f + (busy ? 100 : 0);
					if (score < best_score)
					{
						best_score = score;
						best = i;
					}
				}
			}
			if (best < 0)
				return;
			const int fret = midi - model_->open_midi(best);
			if (fret < 0 || fret >= NUM_FRETS)
				return;
			pluck_string(best, fret, velocity);
			auto &voice = voices_[(size_t)best];
			voice.note = midi;
			voice.note_channel = channel;
		}
		bool holds_midi_note(int channel, int pitch) const
		{
			return std::any_of(voices_.begin(), voices_.end(), [=](const auto &voice)
							   { return voice.holds_midi_note(channel, pitch); });
		}
		void note_off(int midi, int channel = 0)
		{
			for (auto &voice : voices_)
				if (voice.holds_midi_note(channel, midi))
					voice.damp();
		}
		void note_off_channel(int channel) { note_off(-1, channel); }

		void all_off()
		{
			for (auto &e : ebow_)
				e = Ebow();
			for (auto &v : voices_)
			{
				v.active = false;
				v.note = -1;
			}
			for (auto &v : fading_)
				v.active = false;
			for (auto &s : sym_)
				s.on = false;

			feedback_proc_.reset();
			amp_proc_.reset();
			fb_force_.fill(0.0);
		}

		// how many times a sound that was not a number had to be thrown away (it should stay 0)
		int recoveries() const { return recoveries_; }

		void reset_strings()
		{
			for (auto &v : voices_)
				v.active = false;
			for (auto &v : fading_)
				v.active = false;
			for (auto &s : sym_)
				s.on = false;
			sym_set_ = false;
		}
		void pluck_string(int i, int fret, double velocity)
		{
			if (!model_)
				return;
			const Model &m = *model_;
			models::Pluck p;
			p.string = i;
			p.fret = fret;
			p.place = m.place[(size_t)i][(size_t)fret];
			p.gain = m.y0[(size_t)i][(size_t)fret] / Y_REF * std::pow(std::max(velocity, 0.0) / 0.8, live_velocity_curve);
			p.tau = m.tau[(size_t)i][(size_t)fret];
			p.pluck = m.s.pluck;
			p.kind = models::Kind::strike;
			p.pick = m.s.pick;
			p.palm = (live_palm && m.palm_ready) ? m.palm[(size_t)i][(size_t)fret].get() : nullptr;
			start(p);
		}

		// ---- live playing beyond the roll (the DAWLing plugin): any pitch on any string, bends, an e-bow ----

		// where string i sounds `pitch` (a MIDI note, fractional for a bend): the fret nearest to it, then the
		// string as it is there, made to sound exactly that pitch. Within the frets that is the fret itself;
		// past the last one the string is shorter (a fret beyond the neck), below the open string it is heavier
		// (as a bass string is wound): a string can then play any MIDI note. `level` is what the pluck's gain is scaled by so
		// the note is about as loud as a note on the neck.
		models::Place place_for(int i, double pitch, int &fret, double &level) const
		{
			const Model &m = *model_;
			const double open = m.open_midi(i);
			fret = std::max(0, std::min(NUM_FRETS - 1, (int)std::lround(pitch - open)));
			models::Place pl = m.place[(size_t)i][(size_t)fret];
			const double r = std::pow(2.0, (pitch - open - fret) / 12.0);
			level = 1.0;
			const double B0 = pl.B;
			if (r > 1.0 + 1e-9)
			{ // shorter: its length over r, its stiffness felt r^2 more (the force on the bridge grows as it shrinks)
				pl.Leff /= r;
				pl.B *= r * r;
			}
			else if (r < 1.0 - 1e-9)
			{ // heavier (a bass string's winding): the same tension, the waves r slower, its impedance 1 / r
				pl.c *= r;
				pl.Zs /= r;
			}
			// its fundamental exactly r times the fret's (the stiffness raises it: f1 sqrt(1 + B))
			pl.f1 *= r * std::sqrt((1.0 + B0) / (1.0 + pl.B));
			return pl;
		}

		// live: string i struck to sound `pitch` (any MIDI note: see place_for), then held by MIDI note `midi` on
		// `channel` (note_off releases it)
		void pluck_pitch(int i, double pitch, double velocity, int midi = -1, int channel = 0)
		{
			if (!model_ || i < 0 || i >= NUM_STRINGS)
				return;
			const Model &m = *model_;
			int fret = 0;
			double level = 1.0;
			models::Pluck p;
			p.string = i;
			p.place = place_for(i, pitch, fret, level);
			p.fret = fret;
			p.gain = level * m.y0[(size_t)i][(size_t)fret] / Y_REF * std::pow(std::max(velocity, 0.0) / 0.8, live_velocity_curve);
			p.tau = m.tau[(size_t)i][(size_t)fret];
			p.pluck = m.s.pluck;
			p.kind = models::Kind::strike;
			p.pick = m.s.pick;
			p.palm = (live_palm && m.palm_ready) ? m.palm[(size_t)i][(size_t)fret].get() : nullptr;
			start(p);
			auto &voice = voices_[(size_t)i];
			voice.note = midi;
			voice.note_channel = channel;
		}

		// live: a finger landing on string i at another fret (up the neck) or leaving it for a lower one: what
		// rings goes on at the new length, with no new attack (a hammer-on, a pull-off, each fret of a slide).
		// `tap` scales the noise of the finger (0: silent, 1: as the roll's finger noises). The string is then
		// held by MIDI note `midi` on `channel` (note_off releases it), or by what held it before (midi < 0).
		void fret_string(int i, int fret, int midi = -1, int channel = 0, double tap = 0.0)
		{
			if (!model_ || i < 0 || i >= NUM_STRINGS || fret < 0 || fret >= NUM_FRETS)
				return;
			land_pitch(i, model_->open_midi(i) + fret, midi, channel, tap);
		}
		// the same to any pitch (see place_for)
		void land_pitch(int i, double pitch, int midi = -1, int channel = 0, double tap = 0.0)
		{
			if (!model_ || i < 0 || i >= NUM_STRINGS)
				return;
			const Model &m = *model_;
			auto &v = voices_[(size_t)i];
			int fret = 0;
			double level = 1.0;
			const models::Place place = place_for(i, pitch, fret, level);
			const int held = std::max(0, std::min(NUM_FRETS - 1, shown_fret[(size_t)i].load()));
			const bool up = v.active ? place.f1 > v.what.place.f1 : fret > held;
			const models::Action &a = m.action[(size_t)(up ? fret : held)];
			models::Pluck p;
			p.string = i;
			p.fret = fret;
			p.place = place;
			p.gain = std::max(0.0, tap) * (up ? LAND_SHARE : 1.0) * a.h / Y_REF;
			p.tau = up ? TAU_LAND : TAU_LIFT;
			p.pluck = up ? 0.03 : std::max(a.xf / m.string(i).L, 0.02);
			p.kind = up ? models::Kind::land : models::Kind::lift;
			p.pick = m.s.pick;
			p.palm = (live_palm && m.palm_ready) ? m.palm[(size_t)i][(size_t)fret].get() : nullptr;
			const int note = v.note, note_channel = v.note_channel;
			start(p);
			v.note = midi >= 0 ? midi : note;
			v.note_channel = midi >= 0 ? channel : note_channel;
		}

		// live: string i bent `semis` semitones from the pitch it was struck (or last fretted) at: every mode
		// glides there (a bend, a vibrato, MPE's pitch bend of a note)
		void bend_string(int i, double semis)
		{
			if (i < 0 || i >= NUM_STRINGS)
				return;
			voices_[(size_t)i].set_bend(std::pow(2.0, semis / 12.0));
		}
		bool string_rings(int i) const { return i >= 0 && i < NUM_STRINGS && voices_[(size_t)i].active; }

		// live: an e-bow over string i. A coil drives the string with a force at its fundamental (harmonic 2 or
		// more: that mode instead) that keeps it ringing as long as it is held, its strength rising over
		// `attack_s` to `amount` (0..1: how loud the string is held at; 0 lifts it, the string then rings on).
		// Like the real one it holds the string at a level (its pickup listens to the string and drives less as
		// it swings wider).
		void ebow_string(int i, double amount, int harmonic = 1, double attack_s = 0.3)
		{
			if (i < 0 || i >= NUM_STRINGS)
				return;
			auto &e = ebow_[(size_t)i];
			e.target = std::max(0.0, std::min(1.0, amount));
			e.harmonic = std::max(1, std::min(8, harmonic));
			e.attack = std::max(0.005, attack_s);
		}
		bool ebow_on(int i) const { return i >= 0 && i < NUM_STRINGS && (ebow_[(size_t)i].target > 0 || ebow_[(size_t)i].env > 1e-6); }

		void render(float *out, int samples, const models::Transport &tr, float *pickup = nullptr)
		{
			if (live_palm != live_palm_was_)
			{
				live_palm_was_ = live_palm;
				if (live_palm && model_ && model_->palm_ready)
					for (auto &v : voices_)
						if (v.active)
							v.damp(LIVE_PALM_DAMP);
				set_palm(live_palm || song_palm_);
			}
			int pos = 0;
			while (pos < samples)
			{
				const int n = std::min(samples - pos, BLOCK);
				render_part(out + pos, n, tr, pos, pickup ? pickup + pos : nullptr);
				pos += n;
			}
			if (was_playing_ && !tr.playing)
			{
				all_off();
				song_palm_ = false;
				set_palm(live_palm);
				feedback_proc_.reset();
				amp_proc_.reset();
				fb_force_.fill(0.0);
			}
			was_playing_ = tr.playing;
		}

	private:
		static constexpr int BLOCK = 256;
		double sr_ = 48000.0;
		const Model *model_ = nullptr;
		const Performance *perf_ = nullptr;
		std::array<StringVoice, NUM_STRINGS> voices_{}, fading_{};
		std::array<SympatheticString, NUM_STRINGS> sym_{};
		struct SqueakPlay
		{
			const std::vector<float> *sound = nullptr;
			size_t at = 0;
			int string = 0;
			void clear() { sound = nullptr; }
		};
		std::array<SqueakPlay, NUM_STRINGS * 2> squeaks_{};
		std::array<std::vector<double>, NUM_STRINGS> string_force_;
		std::vector<double> total_, others_, mix_;
		std::array<double, 256> pickup_{};
		std::array<std::array<double, 256>, 3> pickup3_{};
		std::array<models::Biquad, 3> pickup_filter_{};
		models::Biquad single_filter_{};
		std::array<float, 3> pickup_gain_{0.0f, 0.0f, 0.0f};
		std::array<float, 3> pickup_target_gain_{0.0f, 0.0f, 0.0f};
		bool sym_set_ = false, relocate_ = true, was_playing_ = false, palm_down_ = false;
		bool song_palm_ = false, live_palm_was_ = false;
		static constexpr double LIVE_PALM_DAMP = 60.0;
		size_t next_ = 0;
		double expected_beat_ = -1.0;

		AmpRig amp_proc_;
		FeedbackProcessor feedback_proc_;
		std::array<double, BLOCK> fb_force_{};
		std::array<float, BLOCK> speaker_{};
		int recoveries_ = 0;

		// a sound that is not a number would stay in every loop (the strings, the larsen's air, the amplifier's
		// filters) and silence the guitar for good: it is thrown away, they start again from silence
		void recover_if_lost(float *out, float *pk, int n)
		{
			bool lost = false;
			for (int t = 0; t < n; ++t)
				lost |= !std::isfinite(out[t]) || (pk != nullptr && !std::isfinite(pk[t]));
			if (!lost)
				return;
			++recoveries_;
			for (int t = 0; t < n; ++t)
			{
				out[t] = 0.0f;
				if (pk != nullptr)
					pk[t] = 0.0f;
			}
			all_off();
			reset_strings();
			single_filter_.z1 = single_filter_.z2 = 0;
			for (auto &f : pickup_filter_)
				f.z1 = f.z2 = 0;
		}

		// the e-bows (one per string): its strength now and asked, the drive's phase, its pickup's level
		struct Ebow
		{
			double target = 0.0, env = 0.0, attack = 0.3, phase = 0.0, gain = 1.0, heard = 0.0;
			int harmonic = 1;
		};
		std::array<Ebow, NUM_STRINGS> ebow_{};
		std::array<std::vector<double>, NUM_STRINGS> ebow_force_{};
		static constexpr double EBOW_RELEASE_S = 0.06;
		static constexpr double EBOW_DRIVE = 0.25;	  // the coil's force at full strength (newtons, before its gain)
		static constexpr double EBOW_HOLD_N = 1.2;	  // the string's force on the bridge it holds at full strength

		// the e-bow's force on string i for n samples (added to what the acoustic feedback gives: fb, may be
		// null); null when it is off
		const double *ebow_drive(int i, int n, const double *fb)
		{
			auto &e = ebow_[(size_t)i];
			const auto &v = voices_[(size_t)i];
			if (e.target <= 0.0 && e.env <= 1e-6)
			{
				e.env = 0.0;
				return fb;
			}
			if (!v.active)
			{ // (nothing to drive: the plugin strikes the string softly first)
				e.env = 0.0;
				return fb;
			}
			auto &buf = ebow_force_[(size_t)i];
			if ((int)buf.size() < n)
				buf.assign((size_t)std::max(n, BLOCK), 0.0);
			const double hz = v.mode_hz(e.harmonic);
			const double dphi = 2 * PI * std::min(hz, 0.45 * sr_) / sr_;
			const double up = 1.0 - std::exp(-1.0 / (e.attack * sr_)), down = 1.0 - std::exp(-1.0 / (EBOW_RELEASE_S * sr_));
			// its pickup: the string's level against the one it holds at, the gain eased towards what keeps it there
			const double aim = EBOW_HOLD_N * e.target;
			const double want = aim > 0 ? std::max(0.0, std::min(1.0, 1.5 * (1.0 - e.heard / aim))) : 0.0;
			e.gain += (want - e.gain) * std::min(1.0, n / (0.01 * sr_));
			for (int t = 0; t < n; ++t)
			{
				e.env += (e.target - e.env) * (e.target > e.env ? up : down);
				buf[(size_t)t] = (fb ? fb[t] : 0.0) + EBOW_DRIVE * e.env * e.gain * std::sin(e.phase);
				e.phase += dphi;
				if (e.phase > 2 * PI)
					e.phase -= 2 * PI;
			}
			return buf.data();
		}

		static constexpr double CARRY_BEATS = 16.0;
		std::array<models::Pending, 64> pending_{};
		int pending_count_ = 0;

		void set_palm(bool down)
		{
			if (down == palm_down_)
				return;
			palm_down_ = down;
			for (int i = 0; i < NUM_STRINGS; ++i)
				if (sym_[(size_t)i].on)
					free_string(i, sym_[(size_t)i].fret, 0.005);
		}

		void free_string(int i, int fret, double fade)
		{
			if (!model_)
				return;
			const Model &m = *model_;
			const models::Palm *palm = (palm_down_ && m.palm_ready) ? m.palm[(size_t)i][(size_t)fret].get() : nullptr;
			auto &s = sym_[(size_t)i];
			s.fret = fret;
			s.palm = palm != nullptr;
			s.set(m.place[(size_t)i][(size_t)fret], palm, m.body, m.losses[(size_t)i], sr_, m.pickups);
			s.free_from_now(fade);
		}

		void start(const models::Pluck &p0)
		{
			const Model &m = *model_;
			models::Pluck p = p0;
			if (live_palm && !p.palm && p.kind == models::Kind::strike && m.palm_ready)
				p.palm = m.palm[(size_t)p.string][(size_t)p.fret].get();
			auto &v = voices_[(size_t)p.string];
			auto &previous = fading_[(size_t)p.string];
			// struck again, the string forgets its note (it fades out); a finger landing or leaving only changes the
			// vibrating length: the new voice carries on what rings
			const bool carries = v.active && p.kind != models::Kind::strike;
			if (v.active)
			{
				previous = v;
				if (!carries)
					previous.fade_out(0.02);
			}
			v.start(p, m.body, m.losses[(size_t)p.string], m.s.brightness, sr_, m.pickups, carries ? &previous : nullptr, voicing);
			if (carries)
				previous.active = false;
			v.note = -1;
			shown_fret[(size_t)p.string].store(p.fret);
			if (!m.s.sympathy)
				return;
			if (p.kind == models::Kind::strike)
				sym_[(size_t)p.string].hold();
			else
				free_string(p.string, p.fret, 0.005);
		}

		void apply(const models::Event &e)
		{
			switch (e.type)
			{
			case models::EventType::pluck:
				start(e.pluck);
				break;
			case models::EventType::damp:
				voices_[(size_t)e.string].damp(e.extra, e.contact, e.land_s > 0.0 ? e.land_s : HAND_LAND_S);
				break;
			case models::EventType::squeak:
				for (auto &s : squeaks_)
					if (!s.sound)
					{
						s.sound = &perf_->squeaks[(size_t)e.squeak];
						s.at = 0;
						s.string = e.string;
						break;
					}
				break;
			case models::EventType::palm_on:
			case models::EventType::palm_off:
				song_palm_ = e.type == models::EventType::palm_on;
				set_palm(song_palm_ || live_palm);
				// the palm leaves the strings: what still rings under it opens up again
				if (!song_palm_ && !live_palm)
					for (auto &v : voices_)
						if (v.active && v.touched())
							v.lift(PALM_LIFT_S);
				break;
			}
		}

		void render_part(float *out, int n, const models::Transport &tr, int offset, float *pk)
		{
			int pos = 0;
			if (pending_count_ > 0 && tr.playing)
			{
				const double advance = n * tr.beats_per_sample;
				int keep = 0;
				for (int k = 0; k < pending_count_; ++k)
				{
					auto &pd = pending_[(size_t)k];
					pd.beats -= advance;
					if (pd.beats <= 0)
						apply(pd.e);
					else
						pending_[(size_t)keep++] = pd;
				}
				pending_count_ = keep;
			}
			const bool song = tr.playing && perf_ && model_ && tr.beats_per_sample > 0;
			double beat = tr.beat + offset * tr.beats_per_sample;
			if (song)
			{
				const double len = perf_->length_beats;
				if (tr.loop && len > 0)
					beat = std::fmod(std::max(beat, 0.0), len);
				if (relocate_ || std::abs(beat - expected_beat_) > 1e-3)
				{
					next_ = perf_->first_at(beat);
					relocate_ = false;
				}
				while (pos < n)
				{
					int until = n;
					bool wrap = false;
					if (tr.loop && len > 0)
					{
						const double to_end = (len - beat) / tr.beats_per_sample;
						if (to_end < until - pos)
						{
							until = pos + std::max(0, (int)std::ceil(to_end));
							wrap = true;
						}
					}
					while (next_ < perf_->events.size())
					{
						const double at = (perf_->events[next_].beat - beat) / tr.beats_per_sample;
						if (at >= until - pos)
							break;
						const int k = pos + std::max(0, (int)std::floor(at));
						if (k > pos)
						{
							synth(out + pos, k - pos, pk ? pk + pos : nullptr);
							beat += (k - pos) * tr.beats_per_sample;
							pos = k;
						}
						apply(perf_->events[next_++]);
					}
					if (until > pos)
					{
						synth(out + pos, until - pos, pk ? pk + pos : nullptr);
						beat += (until - pos) * tr.beats_per_sample;
						pos = until;
					}
					if (wrap)
					{
						beat = 0.0;
						next_ = 0;
						if (until == pos && pos < n && n - pos > 0)
							continue;
					}
				}
				expected_beat_ = beat;
				shown_beat.store(beat + perf_->origin);
			}
			else
			{
				synth(out, n, pk);
				shown_beat.store(tr.playing ? beat : -1.0);
			}
		}

		void synth(float *out, int n, float *pk = nullptr)
		{
			if (n <= 0)
				return;

			const bool hss = pk && model_ && model_->s.sensor == 3;
			std::array<double *, 3> heard = {nullptr, nullptr, nullptr};

			if (pk)
			{
				if (hss)
				{
					for (int k = 0; k < 3; ++k)
					{
						if (pickup_gain_[k] <= 0.0f && pickup_target_gain_[k] <= 0.0f)
							continue;
						for (int t = 0; t < n; ++t)
							pickup3_[k][t] = 0.0;
						heard[k] = pickup3_[k].data();
					}
				}
				else
				{
					for (int t = 0; t < n; ++t)
						pickup_[t] = 0.0;
					heard[0] = pickup_.data();
				}
			}

			const bool fb_on = pk && model_ && model_->s.feedback_amount > 1e-4 && model_->s.is_magnetic_pickup();
			const double *fb_ptr = nullptr;
			if (fb_on)
			{
				for (int t = 0; t < n; ++t)
					fb_force_[(size_t)t] = feedback_proc_.get_acoustic_force();
				fb_ptr = fb_force_.data();
			}

			for (int t = 0; t < n; ++t)
				total_[(size_t)t] = 0.0;
			for (int i = 0; i < NUM_STRINGS; ++i)
			{
				auto &f = string_force_[(size_t)i];
				for (int t = 0; t < n; ++t)
					f[(size_t)t] = 0.0;

				voices_[(size_t)i].render(f.data(), n, heard, ebow_drive(i, n, fb_ptr));
				fading_[(size_t)i].render(f.data(), n, heard, fb_ptr);
			}

			for (auto &s : squeaks_)
			{
				if (!s.sound)
					continue;
				const auto &snd = *s.sound;
				auto &f = string_force_[(size_t)s.string];
				for (int t = 0; t < n && s.at < snd.size(); ++t)
					f[(size_t)t] += snd[s.at++];
				if (s.at >= snd.size())
					s.clear();
			}
			float level[NUM_STRINGS] = {};
			for (int i = 0; i < NUM_STRINGS; ++i)
			{
				const auto &f = string_force_[(size_t)i];
				for (int t = 0; t < n; ++t)
				{
					total_[(size_t)t] += f[(size_t)t];
					level[i] = std::max(level[i], (float)std::abs(f[(size_t)t]));
				}
				auto &e = ebow_[(size_t)i];
				e.heard += (level[i] - e.heard) * std::min(1.0, n / (0.02 * sr_));
			}
			for (int t = 0; t < n; ++t)
				mix_[(size_t)t] = total_[(size_t)t];
			if (model_ && model_->s.sympathy)
			{
				for (int i = 0; i < NUM_STRINGS; ++i)
				{
					if (!sym_[(size_t)i].on)
						continue;
					const auto &f = string_force_[(size_t)i];
					for (int t = 0; t < n; ++t)
						others_[(size_t)t] = total_[(size_t)t] - f[(size_t)t];
					sym_[(size_t)i].render(others_.data(), mix_.data(), n, heard);
				}
			}
			for (int t = 0; t < n; ++t)
				out[t] = (float)mix_[(size_t)t];

			if (pk)
			{
				if (hss)
				{
					float ramp[3];
					for (int k = 0; k < 3; ++k)
						ramp[k] = (pickup_target_gain_[k] - pickup_gain_[k]) / (float)n;

					for (int t = 0; t < n; ++t)
					{
						double sum = 0.0;
						for (int k = 0; k < 3; ++k)
						{
							pickup_gain_[k] += ramp[k];
							if (pickup_gain_[k] > 1e-4f)
								sum += pickup_gain_[k] * pickup_filter_[k].process(pickup3_[k][t]);
							else if (pickup_target_gain_[k] <= 0.0f)
							{
								pickup_filter_[k].z1 = 0;
								pickup_filter_[k].z2 = 0;
							}
						}
						pk[t] = (float)sum;
					}
					for (int k = 0; k < 3; ++k)
						pickup_gain_[k] = pickup_target_gain_[k];
				}
				else
				{
					for (int t = 0; t < n; ++t)
						pk[t] = (float)single_filter_.process(pickup_[t]);
				}

				// the amplifier; the larsen hears its speaker (or the jack's signal when there is none)
				const bool amp = model_ && model_->amp_active;
				if (amp)
					amp_proc_.process(pk, n, speaker_.data());
				if (fb_on)
				{
					for (int t = 0; t < n; ++t)
						feedback_proc_.push(amp ? (double)speaker_[(size_t)t] : (double)pk[t]);
				}
			}
			recover_if_lost(out, pk, n);
			for (int i = 0; i < NUM_STRINGS; ++i)
				shown_level[(size_t)i].store(std::max(level[i], shown_level[(size_t)i].load() * 0.97f));
		}
	};

} // namespace grmg