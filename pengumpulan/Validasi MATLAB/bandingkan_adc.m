function hasil = bandingkan_adc(namaFile)
% Membandingkan ambang dan deteksi pertama per percobaan pada sampel identik.
if nargin == 0
    [nama, folder] = uigetfile('*.bin', 'Pilih rekaman lengkap dari Rekam.ps1');
    if isequal(nama, 0)
        hasil = table();
        return
    end
    namaFile = fullfile(folder, nama);
end

Fs = 20000;
fid = fopen(namaFile, 'r', 'ieee-le');
assert(fid >= 0, 'Rekaman tidak bisa dibuka.');
penutup = onCleanup(@() fclose(fid)); %#ok<NASGU>

latar = baca_adc(fid, 100 * Fs);
ambangEsp = fread(fid, 1, '*single');
assert(isscalar(ambangEsp) && isfinite(ambangEsp), 'Ambang ESP32 tidak valid.');
[rasio, ~] = hitung_rasio(latar);
assert(~isempty(rasio) && nnz(rasio >= 32) <= numel(rasio) * double(single(0.001)), ...
    'Kalibrasi latar tidak valid.');
bin = min(4095, floor(max(double(rasio), 0) * 128));
histogram = accumarray(bin(:) + 1, 1, [4096 1]);
target = ceil(numel(rasio) * (1 - double(single(0.001))));
ambangMatlab = max(single(1.05), single(find(cumsum(histogram) >= target, 1) / 128));

sampelEsp = zeros(5, 1);
sampelMatlab = zeros(5, 1);
for uji = 1:5
    raw = baca_adc(fid, 10 * Fs);
    indeksEsp = fread(fid, 1, '*uint32');
    assert(isscalar(indeksEsp) && indeksEsp <= numel(raw), 'Indeks deteksi ESP32 tidak valid.');
    sampelEsp(uji) = double(indeksEsp);
    [rasio, indeks] = hitung_rasio(raw);
    j = find(conv(double(rasio > ambangMatlab), ones(10, 1), 'full') >= 10, 1);
    if ~isempty(j)
        sampelMatlab(uji) = indeks(j);
    end
end
assert(isempty(fread(fid, 1)), 'Rekaman memiliki data tambahan yang tidak diharapkan.');

waktuEsp = (sampelEsp - 1) / Fs;
waktuMatlab = (sampelMatlab - 1) / Fs;
waktuEsp(sampelEsp == 0) = NaN;
waktuMatlab(sampelMatlab == 0) = NaN;
bedaMs = 1000 * (waktuMatlab - waktuEsp);
hasil = table((1:5)', waktuEsp, waktuMatlab, bedaMs, ...
    'VariableNames', {'Percobaan', 'ESP32_detik', 'MATLAB_detik', 'Selisih_ms'});
fprintf('Ambang ESP32 %.5f | Ambang MATLAB %.5f | Selisih %.5f\n', ...
    ambangEsp, ambangMatlab, double(ambangMatlab) - double(ambangEsp));
fprintf('Waktu dihitung dari awal tiap percobaan. NaN berarti tidak ada deteksi.\n');
fprintf('Isyarat goyangkan kunci diberikan sekitar detik ke-3.\n');
disp(hasil);
end

function raw = baca_adc(fid, n)
raw = fread(fid, n, 'uint16=>single');
assert(numel(raw) == n && all(raw <= 4095), 'Sampel ADC tidak lengkap atau tidak valid.');
end

function [rasio, indeks] = hitung_rasio(raw)
% Pertahankan pembulatan single seperti Detector.h saat menghitung energi.
dc = raw(1);
energi = zeros(size(raw));
alpha = single(0.001);
for k = 1:numel(raw)
    dc = dc + alpha * (raw(k) - dc);
    ac = raw(k) - dc;
    energi(k) = double(ac * ac);
end
jumlah = [0; cumsum(energi)];
sta = 860;
lta = 4300;
langkah = 60;
indeks = (ceil((sta + lta) / langkah) * langkah:langkah:numel(raw)).';
batasSta = indeks - sta;
energiSta = (jumlah(indeks + 1) - jumlah(batasSta + 1)) / sta;
energiLta = (jumlah(batasSta + 1) - jumlah(batasSta - lta + 1)) / lta;
rasio = single(max(energiSta, 0) ./ max(energiLta, 1));
end
