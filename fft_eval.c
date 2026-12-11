/* SPDX-License-Identifier: GPL-2.0-only
 * SPDX-FileCopyrightText: 2012 Simon Wunderlich <sw@simonwunderlich.de>
 * SPDX-FileCopyrightText: 2012 Fraunhofer-Gesellschaft zur Foerderung der angewandten Forschung e.V.
 * SPDX-FileCopyrightText: 2013 Gui Iribarren <gui@altermundi.net>
 * SPDX-FileCopyrightText: 2017 Nico Pace <nicopace@altermundi.net>
 */

/*
 * This program has been created to aid open source spectrum
 * analyzer development for Qualcomm/Atheros AR92xx and AR93xx
 * based chipsets.
 */

#include "fft_eval.h"

#if defined(__APPLE__)
  #include <libkern/OSByteOrder.h>
  #define CONVERT_BE16(val)	val = OSSwapBigToHostInt16(val)
  #define CONVERT_BE32(val)	val = OSSwapBigToHostInt32(val)
  #define CONVERT_BE64(val)	val = OSSwapBigToHostInt64(val)
  #define CONVERT_LE16(val)	val = OSSwapLittleToHostInt16(val)
  #define CONVERT_LE32(val)	val = OSSwapLittleToHostInt32(val)
  #define CONVERT_LE64(val)	val = OSSwapLittleToHostInt64(val)
#elif defined(_WIN32)
  #define __USE_MINGW_ANSI_STDIO 1
  #if __BYTE_ORDER == __LITTLE_ENDIAN
    #define CONVERT_BE16(val)	val = _byteswap_ushort(val)
    #define CONVERT_BE32(val)	val = _byteswap_ulong(val)
    #define CONVERT_BE64(val)	val = _byteswap_uint64(val)
    #define CONVERT_LE16(val)
    #define CONVERT_LE32(val)
    #define CONVERT_LE64(val)
  #elif __BYTE_ORDER == __BIG_ENDIAN
    #define CONVERT_BE16(val)
    #define CONVERT_BE32(val)
    #define CONVERT_BE64(val)
    #define CONVERT_LE16(val)	val = _byteswap_ushort(val)
    #define CONVERT_LE32(val)	val = _byteswap_ulong(val)
    #define CONVERT_LE64(val)	val = _byteswap_uint64(val)
  #else
    #error Endianess undefined
  #endif
#else
  #ifdef	__FreeBSD__
    #include <sys/endian.h>
  #else
    #include <endian.h>
  #endif	/* __FreeBSD__ */
  #define CONVERT_BE16(val)	val = be16toh(val)
  #define CONVERT_BE32(val)	val = be32toh(val)
  #define CONVERT_BE64(val)	val = be64toh(val)
  #define CONVERT_LE16(val)	val = le16toh(val)
  #define CONVERT_LE32(val)	val = le32toh(val)
  #define CONVERT_LE64(val)	val = le64toh(val)
#endif
#include <errno.h>
#include <stdio.h>
#include <math.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static inline size_t size_mul(size_t factor1, size_t factor2)
{
	size_t bytes;

	if (__builtin_mul_overflow(factor1, factor2, &bytes))
		return SIZE_MAX;

	return bytes;
}

static inline size_t size_add(size_t addend1, size_t addend2)
{
	size_t bytes;

	if (__builtin_add_overflow(addend1, addend2, &bytes))
		return SIZE_MAX;

	return bytes;
}

#define flex_array_size(p, member, count) \
	size_mul(count, sizeof(*(p)->member))

#define struct_size(p, member, count) \
	size_add(sizeof(*(p)), flex_array_size(p, member, count))

struct scanresult *result_list;
int scanresults_n;

/* read_file - reads an file into a big buffer and returns it
 *
 * @fname: file name
 *
 * returns the buffer with the files content
 */
static char *read_file(char *fname, size_t *size)
{
	FILE *fp;
	char *buf = NULL;
	char *newbuf;
	size_t ret;

	fp = fopen(fname, "rb");

	if (!fp)
		return NULL;

	*size = 0;
	while (!feof(fp)) {

		newbuf = realloc(buf, *size + 4097);
		if (!newbuf) {
			free(buf);
			fclose(fp);
			return NULL;
		}

		buf = newbuf;

		ret = fread(buf + *size, 1, 4096, fp);
		if (ferror(fp)) {
			free(buf);
			fclose(fp);
			return NULL;
		}

		*size += ret;
	}
	fclose(fp);

	if (buf)
		buf[*size] = '\0';

	return buf;
}

static void reverse_array(kiss_fft_cpx *array, size_t len) {
	size_t i;
	kiss_fft_cpx tmp;

	for (i = 0; i < len / 2; i++) {
		tmp = array[i];
		array[i] = array[len-i-1];
		array[len-i-1] = tmp;
	}
}

static void fftshift(kiss_fft_cpx *array, size_t len) {
	reverse_array(array, len);
	reverse_array(array, len / 2);
	reverse_array(array + len / 2, len - len / 2);
}

/*
 * is_zero - checks whether all FFT bins are zero
 *
 * @data: FFT bins
 * @len: number of FFT bins
 *
 * returns 1 when no bin contains a value, 0 otherwise.
 */
static int is_zero(const u8 *data, size_t len)
{
	size_t i;

	for (i = 0; i < len; i++) {
		if (data[i] != 0)
			return 0;
	}

	return 1;
}

/*
 * is_valid_max_exp - checks whether the bins can be scaled by the exponent
 *
 * @max_exp: exponent of the sample
 *
 * returns 1 when the exponent can be used, 0 otherwise.
 */
static int is_valid_max_exp(u8 max_exp)
{
	if (max_exp > SPECTRAL_MAX_EXP) {
		fprintf(stderr, "invalid max_exp %d\n", max_exp);
		return 0;
	}

	return 1;
}

static struct scanresult *scanresult_alloc(size_t size,
					   const struct fft_sample_tlv *tlv,
					   size_t sample_len)
{
	struct scanresult *result;

	result = malloc(size);
	if (!result)
		return NULL;

	result->next = NULL;
	memcpy(&result->sample, tlv, sample_len);

	return result;
}

/*
 * read_scandata - reads the fft scandata and compiles a linked list of datasets
 *
 * @fname: file name
 *
 * returns 0 on success, -1 on error.
 */
int fft_eval_init(char *fname)
{
	char *pos, *scandata;
	size_t len, sample_len;
	size_t rel_pos, remaining_len;
	struct scanresult *result;
	struct fft_sample_tlv *tlv;
	struct scanresult *tail = result_list;
	int handled, bins;
	kiss_fft_cfg fft_cfg = NULL;
	kiss_fft_cpx *fft_input = NULL;
	size_t samples, i;
	size_t nfft = 0;

	scandata = read_file(fname, &len);
	if (!scandata)
		return -1;

	pos = scandata;

	while ((uintptr_t)(pos - scandata) < len) {
		rel_pos = pos - scandata;
		remaining_len = len - rel_pos;

		if (remaining_len < sizeof(*tlv)) {
			fprintf(stderr, "Found incomplete TLV header at position 0x%zx\n", rel_pos);
			break;
		}

		tlv = (struct fft_sample_tlv *) pos;
		CONVERT_BE16(tlv->length);
		sample_len = sizeof(*tlv) + tlv->length;

		if (remaining_len < sample_len) {
			fprintf(stderr, "Found incomplete TLV at position 0x%zx\n", rel_pos);
			break;
		}

		pos += sample_len;

		result = NULL;
		handled = 0;
		switch (tlv->type) {
		case ATH_FFT_SAMPLE_HT20:
			bins = SPECTRAL_HT20_NUM_BINS;

			if (sample_len != sizeof(result->sample.ht20) + bins) {
				fprintf(stderr, "wrong sample length (have %zu, expected %zu)\n",
					sample_len, sizeof(result->sample.ht20) + bins);
				break;
			}

			result = scanresult_alloc(struct_size(result, sample.ht20.data, bins),
						  tlv, sample_len);
			if (!result)
				break;

			/*
			 * The signal strength of a bin is calculated relative to
			 * the sum of all bins. This is not possible when there
			 * is no data at all.
			 */
			if (is_zero(result->sample.ht20.data, SPECTRAL_HT20_NUM_BINS))
				break;

			if (!is_valid_max_exp(result->sample.ht20.max_exp))
				break;

			CONVERT_BE16(result->sample.ht20.freq);
			CONVERT_BE16(result->sample.ht20.max_magnitude);
			CONVERT_BE64(result->sample.ht20.tsf);

			handled = 1;
			break;
		case ATH_FFT_SAMPLE_HT20_40:
			bins = SPECTRAL_HT20_40_NUM_BINS;

			if (sample_len != sizeof(result->sample.ht40) + bins) {
				fprintf(stderr, "wrong sample length (have %zu, expected %zu)\n",
					sample_len, sizeof(result->sample.ht40) + bins);
				break;
			}

			result = scanresult_alloc(struct_size(result, sample.ht40.data, bins),
						  tlv, sample_len);
			if (!result)
				break;

			/*
			 * The position of the secondary channel is required to
			 * calculate the center frequency of the sample.
			 */
			if (result->sample.ht40.channel_type != NL80211_CHAN_HT40PLUS &&
			    result->sample.ht40.channel_type != NL80211_CHAN_HT40MINUS) {
				fprintf(stderr, "invalid channel type %d\n",
					result->sample.ht40.channel_type);
				break;
			}

			/* lower and upper half are evaluated independently */
			if (is_zero(result->sample.ht40.data,
				    SPECTRAL_HT20_40_NUM_BINS / 2) ||
			    is_zero(result->sample.ht40.data + SPECTRAL_HT20_40_NUM_BINS / 2,
				    SPECTRAL_HT20_40_NUM_BINS / 2))
				break;

			if (!is_valid_max_exp(result->sample.ht40.max_exp))
				break;

			CONVERT_BE16(result->sample.ht40.freq);
			CONVERT_BE64(result->sample.ht40.tsf);
			CONVERT_BE16(result->sample.ht40.lower_max_magnitude);
			CONVERT_BE16(result->sample.ht40.upper_max_magnitude);

			handled = 1;
			break;
		case ATH_FFT_SAMPLE_ATH10K:
			if (sample_len < sizeof(result->sample.ath10k.header)) {
				fprintf(stderr, "wrong sample length (have %zu, expected at least %zu)\n",
					sample_len, sizeof(result->sample.ath10k.header));
				break;
			}

			bins = sample_len - sizeof(result->sample.ath10k.header);

			if (bins != 64 &&
			    bins != 128 &&
			    bins != 256) {
				fprintf(stderr, "invalid bin length %d\n", bins);
				break;
			}

			result = scanresult_alloc(struct_size(result, sample.ath10k.data, bins),
						  tlv, sample_len);
			if (!result)
				break;

			/*
			 * Zero noise level should not happen in a real environment
			 * but some datasets contain it which creates bogus results.
			 */
			if (result->sample.ath10k.header.noise == 0)
				break;

			if (is_zero(result->sample.ath10k.data, bins))
				break;

			if (!is_valid_max_exp(result->sample.ath10k.header.max_exp))
				break;

			CONVERT_BE16(result->sample.ath10k.header.freq1);
			CONVERT_BE16(result->sample.ath10k.header.freq2);
			CONVERT_BE16(result->sample.ath10k.header.noise);
			CONVERT_BE16(result->sample.ath10k.header.max_magnitude);
			CONVERT_BE16(result->sample.ath10k.header.total_gain_db);
			CONVERT_BE16(result->sample.ath10k.header.base_pwr_db);
			CONVERT_BE64(result->sample.ath10k.header.tsf);

			handled = 1;
			break;
		case ATH_FFT_SAMPLE_ATH11K:
			if (sample_len < sizeof(result->sample.ath11k.header)) {
				fprintf(stderr, "wrong sample length (have %zu, expected at least %zu)\n",
					sample_len, sizeof(result->sample.ath11k.header));
				break;
			}

			bins = sample_len - sizeof(result->sample.ath11k.header);

			if (bins != 16 &&
			    bins != 32 &&
			    bins != 64 &&
			    bins != 128 &&
			    bins != 256 &&
			    bins != 512) {
				fprintf(stderr, "invalid bin length %d\n", bins);
				break;
			}

			result = scanresult_alloc(struct_size(result, sample.ath11k.data, bins),
						  tlv, sample_len);
			if (!result)
				break;

			/*
			 * Zero noise level should not happen in a real environment
			 * but some datasets contain it which creates bogus results.
			 */
			if (result->sample.ath11k.header.noise == 0)
				break;

			if (is_zero(result->sample.ath11k.data, bins))
				break;

			if (!is_valid_max_exp(result->sample.ath11k.header.max_exp))
				break;

			CONVERT_BE16(result->sample.ath11k.header.freq1);
			CONVERT_BE16(result->sample.ath11k.header.freq2);
			CONVERT_BE16(result->sample.ath11k.header.max_magnitude);
			CONVERT_BE16(result->sample.ath11k.header.rssi);
			CONVERT_BE32(result->sample.ath11k.header.tsf);
			CONVERT_BE32(result->sample.ath11k.header.noise);

			handled = 1;
			break;
		case MT7996_SPECTRUM_TYPE:
			if (sample_len < sizeof(result->sample.mt7996.header)) {
				fprintf(stderr, "wrong sample length (have %zu, expected at least %zu)\n",
					sample_len, sizeof(result->sample.mt7996.header));
				break;
			}

			samples = mt7996_sample_count((struct mt7996_spectrum_capture *)tlv);
			if (!samples || samples > MT7996_SPECTRUM_MAX_SAMPLES) {
				fprintf(stderr, "invalid capture containing %zu samples\n", samples);
				break;
			}

			if (!fft_cfg || !fft_input || nfft != samples) {
				kiss_fft_free(fft_cfg);
				free(fft_input);
				nfft = samples;
				fft_cfg = kiss_fft_alloc(nfft, 0, NULL, NULL);
				fft_input = malloc(sizeof(kiss_fft_cpx) * nfft);
				if (!fft_cfg || !fft_input) {
					fprintf(stderr, "fft not available: out of memory\n");
					kiss_fft_free(fft_cfg);
					free(fft_input);
					break;
				}
			}

			result = scanresult_alloc(struct_size(result, sample.mt7996.fft, nfft),
						  tlv, sizeof(struct mt7996_spectrum_capture));
			if (!result)
				break;

			CONVERT_LE32(result->sample.mt7996.header.seq);
			CONVERT_LE64(result->sample.mt7996.header.timestamp);
			CONVERT_LE32(result->sample.mt7996.header.capture_node);
			CONVERT_LE32(result->sample.mt7996.header.center_freq_mhz);
			CONVERT_LE16(result->sample.mt7996.header.bandwidth_mhz);
			CONVERT_LE16(result->sample.mt7996.header.samplerate_mhz);
			CONVERT_LE16(result->sample.mt7996.header.gain_mb);

			for (i = 0; i < nfft; i++) {
				int32_t raw_i, raw_q;

				raw_i = ((struct mt7996_spectrum_capture *)tlv)->raw[i].i;
				raw_q = ((struct mt7996_spectrum_capture *)tlv)->raw[i].q;
				CONVERT_LE32(raw_i);
				CONVERT_LE32(raw_q);
				fft_input[i].r = raw_i;
				fft_input[i].i = raw_q;
			}

			kiss_fft(fft_cfg, fft_input, result->sample.mt7996.fft);
			fftshift(result->sample.mt7996.fft, nfft);
			result->sample.mt7996.nfft = nfft;

			handled = 1;
			break;
		default:
			fprintf(stderr, "unknown sample type (%d) at position 0x%zx\n",
				tlv->type, rel_pos);
			break;
		}

		if (!handled) {
			free(result);
			continue;
		}

		if (tail)
			tail->next = result;
		else
			result_list = result;

		tail = result;

		scanresults_n++;
	}

	fprintf(stderr, "read %d scan results\n", scanresults_n);
	kiss_fft_free(fft_cfg);
	fft_cfg = NULL;
	free(fft_input);
	fft_input = NULL;
	free(scandata);

	return 0;
}

void fft_eval_exit(void)
{
	struct scanresult *list = result_list;
	struct scanresult *next;

	while (list) {
		next = list->next;
		free(list);
		list = next;
	}

	result_list = NULL;
}

void fft_eval_usage(const char *prog)
{
	if (!prog)
		prog = "fft_eval";

	fprintf(stderr, "\n");
	fprintf(stderr, "scanfile is generated by the spectral analyzer feature\n");
	fprintf(stderr, "of your wifi card. If you have a AR92xx or AR93xx based\n");
	fprintf(stderr, "card, try:\n");
	fprintf(stderr, "\n");
	fprintf(stderr, "ip link set dev wlan0 up\n");
	fprintf(stderr, "echo chanscan > /sys/kernel/debug/ieee80211/phy0/ath9k/spectral_scan_ctl\n");
	fprintf(stderr, "iw dev wlan0 scan\n");
	fprintf(stderr, "cat /sys/kernel/debug/ieee80211/phy0/ath9k/spectral_scan0 > /tmp/fft_results\n");
	fprintf(stderr, "echo disable > /sys/kernel/debug/ieee80211/phy0/ath9k/spectral_scan_ctl\n");
	fprintf(stderr, "%s /tmp/fft_results\n", prog);
	fprintf(stderr, "\n");
	fprintf(stderr, "for AR98xx based cards, you may use:\n");
	fprintf(stderr, "ip link set dev wlan0 up\n");
	fprintf(stderr, "echo background > /sys/kernel/debug/ieee80211/phy0/ath10k/spectral_scan_ctl\n");
	fprintf(stderr, "echo trigger > /sys/kernel/debug/ieee80211/phy0/ath10k/spectral_scan_ctl\n");
	fprintf(stderr, "iw dev wlan0 scan\n");
	fprintf(stderr, "echo disable > /sys/kernel/debug/ieee80211/phy0/ath10k/spectral_scan_ctl\n");
	fprintf(stderr, "cat /sys/kernel/debug/ieee80211/phy0/ath10k/spectral_scan0 > /tmp/fft_results\n");
	fprintf(stderr, "%s /tmp/fft_results\n", prog);
	fprintf(stderr, "\n");
	fprintf(stderr, "(NOTE: maybe debugfs must be mounted first: mount -t debugfs none /sys/kernel/debug/ )\n");
	fprintf(stderr, "\n");
	fprintf(stderr, "For ath11k based cards, use:\n");
	fprintf(stderr, "ip link set dev wlan0 up\n");
	fprintf(stderr, "echo background > /sys/kernel/debug/ieee80211/phy0/ath11k/spectral_scan_ctl\n");
	fprintf(stderr, "echo trigger > /sys/kernel/debug/ieee80211/phy0/ath11k/spectral_scan_ctl\n");
	fprintf(stderr, "iw dev wlan0 scan\n");
	fprintf(stderr, "echo disable > /sys/kernel/debug/ieee80211/phy0/ath11k/spectral_scan_ctl\n");
	fprintf(stderr, "cat /sys/kernel/debug/ieee80211/phy0/ath11k/spectral_scan0 > /tmp/fft_results\n");
	fprintf(stderr, "%s /tmp/fft_results\n", prog);
	fprintf(stderr, "\n");
	fprintf(stderr, "(NOTE: maybe debugfs must be mounted first: mount -t debugfs none /sys/kernel/debug/ )\n");
	fprintf(stderr, "\n");

}
