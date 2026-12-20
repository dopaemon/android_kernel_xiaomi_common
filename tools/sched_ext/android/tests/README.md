# Kiểm tra DoraCore Toolkit trên QEMU ARM64

Chạy từ thư mục `tools/sched_ext/android` với Python 3.9+, `qemu-system-aarch64`,
JDK, `apksigner` trong PATH hoặc Android SDK tại `ANDROID_HOME`. Cần trình biên
dịch ARM64 hỗ trợ liên kết tĩnh. Mặc định dùng `aarch64-linux-gnu-gcc`, có thể
truyền `--cc /đường/dẫn/aarch64-linux-android28-clang` từ Android NDK.

Chuẩn bị APK đã ký, BusyBox ARM64 liên kết tĩnh (đã thử gói Debian
`busybox-static:arm64`) và `Image` DoraCore ARM64 khởi động được với QEMU
`virt`, PL011, initramfs gzip, devtmpfs, BTF, BORE và sched_ext.
Kernel cần xuất `ext.enabled` trong `/proc/self/sched`.

```sh
python3 tests/run.py /path/DoraCore.apk --image /path/Image \
  --busybox /path/busybox --cpus 4 --log /tmp/doracore-qemu.log
```

Bộ thử xác minh chữ ký APK, biên dịch `work.c`, tạo initramfs tạm rồi chạy
các script và chương trình SCX trích từ APK trong máy ảo không có mạng.
Khi thành công, lệnh trả mã 0 và in `QA_ALL_PASS`. Dùng `--scx-only` để
bỏ qua Toolkit hoặc `--timeout 2400` nếu máy chậm.

Các bài thử kiểm tra BORE mặc định, ba chế độ SCX, chuyển chế độ và bảo vệ
scheduler do tiến trình khác bật. Toolkit đọc sáu nhóm dữ liệu và nhận diện
module. Các bài thử ghi chỉ dùng nút phần cứng và dịch vụ Android giả lập
để kiểm tra giới hạn CPU/GPU, từ chối giá trị sai, tạm dừng sạc, đối chiếu,
áp dụng lại và xóa cấu hình. Bộ thử kiểm tra ZIP Boot trong APK và xác nhận
`dc.sh` khớp với `toolkit.sh`. Khi có `/dev/doracore`, bộ thử xác nhận app
nhận diện module Boot và bật tắt cờ ép tần số quét mà SCX vẫn tắt.

Mốc `QA_WRITEBACK_PASS` dùng bốn sysctl bộ nhớ thật trên máy khách tạm.
Bài thử chuyển từ phần trăm sang byte, kiểm tra giá trị cũ và giới hạn,
đối chiếu cấu hình đã lưu rồi khôi phục phần trăm. Bài thử yêu cầu máy
khách khởi động ở chế độ phần trăm. Mốc `QA_ZRAM_FIXTURE_PASS` dùng tệp
mô phỏng trong tmpfs để thử bốn mức nén và từ chối giá trị sai.

Bộ thử chạy hai script khởi động với dịch vụ Android giả lập và gọi trực tiếp
`relock` để kiểm tra khôi phục tần số. Chưa thử sự kiện inotify của Android.
Cần thử riêng giao diện, quyền root Android, khởi động lại và thao tác ghi
trên điện thoại thật.

Bản 4.0 còn trích `explorer.sh` và `controls.tsv` từ APK. Trước khi mô phỏng
phần cứng, bộ thử quét sáu nhóm dữ liệu trên kernel khách. Nó đọc từng mục
trong danh mục nâng cao xuất hiện trên máy khách và kiểm tra phản hồi.
Số mục đọc thành công được in ở dòng `QA_READ_COUNT`. Bộ thử ghi một
giá trị BORE hợp lệ, đọc lại và khôi phục giá trị cũ. Các trường hợp giá trị
ngoài giới hạn, giá trị đã thay đổi và đường dẫn ngoài danh mục phải bị từ chối.

Mốc `QA_VECTOR_PASS` yêu cầu ghi và khôi phục cả ba trường `tcp_rmem`
và cả bốn trường `cpu_ratios` của UKSM. Bộ thử kiểm tra từ chối chuỗi
thiếu hoặc thừa trường, thứ tự sai, tỷ lệ không thể đọc lại chính xác và
giá trị cũ đã thay đổi. Các lần ghi này chỉ chạy trong máy khách QEMU.

Mốc `QA_SLAB_PASS` xác nhận lệnh thu hồi slab trống trên cache kmalloc-512
của máy khách. Bộ thử từ chối đường dẫn ngoài danh mục, tham số bổ sung và
yêu cầu dùng trình chỉnh giá trị để chạy lệnh. Với `validate`, bộ thử kiểm
tra cả bước thăm dò lẫn thực thi. Tùy cờ gỡ lỗi của cache, kết quả phải là
`QA_SLAB_VALIDATE_DISABLED` hoặc `QA_SLAB_VALIDATE_ACCEPTED`.

Thêm `--ufs` nếu QEMU có thiết bị `ufs` và `ufs-lu`. Bộ thử tạo hai
ổ ảo 256 MiB bằng `null-co`, không gắn ổ vật lý. Kernel cần có UFS PCI,
SCSI và các bộ lập lịch BFQ, mq-deadline, Kyber, ADIOS. Bộ thử đối chiếu
bí danh và đường dẫn trong cả hai lần quét, thử ghi nhầm đích, so sánh
hai ổ khi đổi bộ lập lịch và kích thước đọc trước riêng của sdb, rồi đọc
các mục nâng cao sau mỗi lần đổi bộ lập lịch. Xem `QA_UFS_ISOLATION_PASS`,
`QA_UFS_READ` và `QA_UFS_PASS`.

Có thể dùng `--accel hvf` trên máy Mac ARM64 có Hypervisor.framework.
Khi đó QEMU chạy với CPU host. Mặc định vẫn là TCG với CPU max.

Mốc `QA_BLOCK_PASS` dùng ổ loop0 trống và kiểm tra loop1 vẫn dùng
`none`. Kernel cần hỗ trợ loop, diskseq, BFQ, mq-deadline, Kyber và ADIOS.
Trong máy khách, bộ thử đổi lịch qua từng chế độ, đọc các mục được hỗ
trợ, thử giới hạn BFQ, thời hạn ADIOS và từ chối chỉ số ổ sai.
`QA_DEPTH_REJECTED` kiểm tra độ sâu và `async_depth` của mq-deadline
được giữ nguyên. `QA_BDI_REBIND_PASS` thử gắn tệp RAM vào loop1 rồi
từ chối lệnh dùng chỉ số ổ trước đó dù giá trị cũ vẫn khớp. Với
`--ufs`, cả hai ổ đều phải từ chối đổi độ sâu hàng đợi SCSI.

Thêm `--f2fs-image FILE` để thử F2FS sau mốc `QA_EXPLORER_PASS`. Cần
kernel hỗ trợ loop, device mapper tuyến tính, F2FS, bộ nhớ đệm nén và
thống kê I/O. Trên Linux có `f2fs-tools`, tạo một ảnh mới trong thư mục
tạm riêng rồi dùng ảnh đó cho máy khách.

```sh
scratch=$(mktemp -d)
truncate -s 160M "$scratch/test.img"
mkfs.f2fs -O extra_attr,compression "$scratch/test.img"
python3 tests/run.py /path/DoraCore.apk --image /path/Image \
  --busybox /path/busybox --f2fs-image "$scratch/test.img"
```

Chỉ dùng tệp thường tối đa 256 MiB dành riêng cho phép thử. Bộ thử sao chép tệp vào
initramfs. Chỉ máy khách gắn bản sao qua loop2 và `dm-linear` tại `/mnt`.
`QA_F2FS_RESTORED 36` xác nhận 36 mục đã được ghi, đọc lại rồi khôi phục.
Mục thứ 37, `atgc_age_threshold`, bị khóa khi ATGC chưa hoạt động trên
ảnh mới. `QA_F2FS_REMOUNT_PASS` xác nhận lệnh dùng mã nhận diện cũ bị
từ chối sau khi tháo và gắn lại cùng ổ, dù giá trị vẫn khớp.
`QA_F2FS_LOCKS_PASS` kiểm tra các giới hạn khi gắn chỉ đọc, tắt bộ đệm nén,
đổi đơn vị discard, giảm số nhật ký hoạt động hoặc tắt checkpoint.
Bài thử cũng kiểm tra luồng GC khi bật hoặc tắt `gc_merge` cùng
`background_gc=off`. Trong bản sao tạm của script thử, máy khách thay
phân vùng ngay trước lúc ghi. Mốc `QA_F2FS_REPLACEMENT_PASS` xác nhận
lệnh thất bại và giá trị trên phân vùng mới vẫn nguyên vẹn.
Mốc cuối của nhóm là `QA_F2FS_PASS`.

Mốc `QA_NETWORK_PASS` cần CONFIG_DUMMY, CONFIG_RPS và CONFIG_XPS.
Trong máy khách, `qa-netdev` tạo giao diện dummy chưa bật với hai hàng
đợi mỗi chiều. Bộ thử đọc, ghi và khôi phục 13 giá trị RPS, XPS, RFS,
ARP và NDP, đồng thời kiểm tra trường hợp sai chiều, sai bit, sai định
dạng, chỉ số giao diện và giá trị cũ đã thay đổi. Không phát lưu lượng hay
đo thông lượng. Với `--isolate-cpu1` và ít nhất hai CPU, kernel khởi động
cùng `isolcpus=1`. Mốc `QA_RPS_ISOLATION_PASS` kiểm tra việc từ chối CPU
bị cô lập vẫn giữ nguyên mặt nạ RPS mặc định khác 0.

Mốc `QA_BQL_PASS` kiểm tra ba thiết lập BQL của hàng đợi TX loopback
trên QEMU. Bộ thử từ chối giá trị cũ sai, giới hạn đảo ngược, giá trị vượt
trần và thời gian ngoài danh sách. Sau khi thử, cả ba giá trị phải khớp
mức ban đầu. Bài thử không đo tốc độ truyền.

Mốc `QA_WALT_FIXTURE_PASS` chạy ở cuối phiên QEMU. Bộ thử che `/proc`
và `/sys` bằng tmpfs trong máy khách dùng một lần rồi tạo 17 tệp mô phỏng
WALT, LPASS và FTS. Mỗi tệp phải qua đọc, ghi, đọc lại và khôi phục.
Bộ thử cũng kiểm tra dãy thiếu trường, giá trị sai và cặp ngưỡng không
hợp lệ. Kết quả chỉ xác nhận cách app xử lý dữ liệu. Hiệu ứng trên CPU,
mic và màn hình cảm ứng cần được kiểm tra riêng trên thiết bị thật.

Phép thử riêng ổ UFS kiểm tra tăng đọc trước từ 128 lên 8.192 KiB và giảm
về 512 rồi 128 KiB, đồng thời theo dõi ổ còn lại. Trên thiết bị có dữ liệu
quét cũ, có thể chạy lại bài thử đối chiếu mà không cần kết nối ADB.

Mốc `QA_POWER_PASS` kiểm tra bật, tắt và khôi phục nhật ký quản lý nguồn,
nguồn đánh thức PL011 và mặt nạ CPU của nvme-wq trên máy khách ARM64.
`QA_POWER_FIXTURE_PASS` dùng tệp tạm trên tmpfs cho liên kết ASoC và
hàng đợi tuần tự. Không đưa máy vào trạng thái ngủ trong các phép thử này.

`QA_DELAY_DRIVERS_PASS` đối chiếu cổng nối tiếp có tự ngủ với thiết bị
không cho đọc. Bộ thử kiểm tra độ trễ và chính sách nguồn trước và sau
khi quét. `QA_DELAY_FIXTURES_PASS` kiểm tra giới hạn, tên có khoảng trắng,
tệp mất sau khi quét, giá trị không hợp lệ và trường hợp thiếu uevent.

Mốc `QA_NET_CONF_PASS` cần `CONFIG_IPV6_ROUTER_PREF=y` để có tệp
`router_probe_interval`. `QA_CONF_VERIFY_PASS` dùng tmpfs để mô phỏng
giao diện tên `conf` và thay đổi chính sách chung sau khi đã ghi.
Bộ thử mạng kiểm tra 11 mục trên giao diện dummy và 5 mục
multicast trong máy khách. Bộ thử so sánh giá trị cũ và mới, khôi phục
từng mục, từ chối địa chỉ `conf/all` và kiểm tra trường hợp dữ liệu
xác nhận đã cũ. Không phát lưu lượng hoặc thử kết nối ra mạng.

Mốc `QA_GAME_AFFINITY_PASS` kiểm tra và khôi phục cờ tự ghim CPU trên
máy khách có Oplus Game Opt. Không đặt PID trò chơi. Mốc
`QA_GAME_FIXTURE_PASS` dùng tệp tạm cho ba chính sách CPU và điều khiển
theo dõi khung hình. Bộ thử xác nhận app từ chối dãy thiếu trường, xung
không được hỗ trợ, bảng thiếu CPU hoặc có CPU trùng và hai tệp WALT mà
thao tác đọc có thể thay đổi cấu hình.
