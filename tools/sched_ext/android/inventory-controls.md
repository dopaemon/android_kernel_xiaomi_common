# Danh mục tinh chỉnh DoraCore

[controls.tsv](android/app/src/main/assets/controls.tsv) chứa **625 mẫu đường dẫn** thuộc 10 nhóm. Có 356 đường dẫn cố định, 109 mẫu chỉ dùng `#` cho chỉ số và 148 mẫu chỉ dùng `@` cho tên ổ, phân vùng, hàng đợi, cache, mã thiết bị hoặc giao diện mạng. Năm mẫu `**` dành cho quản lý điện năng và bảy mẫu BQL, RPS, RFS và XPS dùng đồng thời `**`, `@` và `#` để nhận diện đúng thiết bị, giao diện và hàng đợi nhận hoặc truyền. Mục tự ngủ chỉ xuất hiện trong Tinh chỉnh khi driver cho đọc. Mỗi mẫu có thể khớp nhiều nút hoặc không khớp nút nào. Số mục trên điện thoại còn phụ thuộc vào driver, module đang nạp, governor, bộ lập lịch I/O và quyền truy cập.

Đã đối chiếu mã nguồn trong cây kernel với cấu hình mayfly của bản dựng `dbd4cbb5081e` trên Waipio. Bản khai báo riêng dùng mã nguồn `d807bb2a3f9b`. Đã quét tên và quyền trên mayfly, chưa thử ghi trên điện thoại thật.

| Nhóm | Mẫu | Phạm vi |
| --- | ---: | --- |
| CPU | 105 | UCLAMP, CPU idle, SCHED_DEADLINE, BORE, PELT, WALT, core_ctl và các governor schedutil, conservative, walt |
| GPU | 14 | Hàng đợi Adreno, L3, DCVS, Đánh thức Adreno, bộ hẹn giờ nghỉ KGSL, điều khiển bus và hệ số tải Adreno TZ |
| Trò chơi | 13 | Oplus Game Opt, cửa sổ tải khung hình, Game First và tăng tốc tác vụ nặng |
| Bộ nhớ | 97 | Memlat, SLUB, MGLRU, kcompressd, bảo vệ trang hoạt động, DDR, LLCC, VM, gom bộ nhớ, THP, khugepaged, UKSM, Oplus và hàng đợi ZRAM |
| Lưu trữ | 187 | EXT4, EROFS, BDI, loop, RAM disk, UFS, eMMC, device mapper, F2FS, BFQ, Kyber, ADIOS và mq-deadline |
| Mạng | 145 | RPS, RFS, XPS, BQL, IGMP, MLD, ARP, NDP, GRO, UDP, TCP Brutal, bộ đệm, NAPI, TCP, BIC, CUBIC và H-TCP |
| Màn hình | 3 | Chu kỳ đo FPS của SDE, thời gian ngắt và độ chính xác dấu thời gian DRM |
| Pin | 3 | Nguồn đánh thức, độ trễ tắt âm thanh và công tắc quản lý ngưỡng sạc của Qualcomm |
| Thiết bị nhập | 23 | FTS, LPASS, Xiaomi, USB HID, Wacom, tay cầm, Magic Mouse và bàn phím Apple |
| Hệ thống | 35 | Xiaomi power_save, Oplus UX, Binder, workqueue, ngủ bất đồng bộ và thời gian chờ USB |

## Cách đọc và hoàn tác

Tệp UTF-8 dùng tab, không có dòng tiêu đề. Bảy cột lần lượt là đường dẫn, nhóm, nhãn tiếng Anh, nhãn tiếng Việt, quy tắc giá trị, đơn vị và vị trí khai báo trong mã nguồn. Dấu `-` ở cột đơn vị nghĩa là không kèm đơn vị. Khoảng `min:max` gồm cả hai đầu. Các giá trị cách nhau bằng `|` là lựa chọn riêng biệt và phân biệt chữ hoa, chữ thường. Giới hạn trong app có thể hẹp hơn giới hạn của driver.

Ghi lại giá trị ban đầu trước khi thay đổi. Trình điều khiển kiểm tra lại giá trị cũ ngay trước khi ghi và đối chiếu kết quả sau khi ghi. Với THP, lựa chọn hiện hành nằm trong ngoặc vuông. Nếu giá trị cũ nằm ngoài quy tắc hoặc đã thay đổi, hãy đọc lại trước khi tiếp tục. Muốn hoàn tác một giá trị đơn, chọn lại giá trị đã ghi nhận. Đổi chế độ quét UKSM còn đặt lại giới hạn CPU, tỷ lệ và khoảng thời gian quét. Khôi phục riêng các tham số đã tùy chỉnh trước đó. Nếu dịch vụ hệ thống đang quản lý cùng một nút, giá trị có thể đổi lại. Các thay đổi ở đây không được lưu vào cấu hình khởi động của Toolkit.

## Giới hạn theo driver

- **CPU.** Mayfly bật `CONFIG_SCHED_BORE=y` và `CONFIG_SCHED_WALT=m`. Các nút WALT phụ thuộc vào module. Mã 4 của chính sách cửa sổ tải bị loại vì [walt.h](../../../kernel/sched/walt/walt.h#L458) định nghĩa nó là trạng thái không hợp lệ.
- **Bộ nhớ.** Cấu hình dùng trang 4 KiB, `CONFIG_TRANSPARENT_HUGEPAGE=y`, `CONFIG_THP_ANON_64K_MADVISE=y`, `CONFIG_UKSM=y` và `CONFIG_ZRAM=m`. Với ZRAM, danh mục cho chỉnh đọc trước, chính sách gộp yêu cầu, thống kê I/O và giới hạn nén bổ sung khi ghi.
- **Lưu trữ.** Các tệp trong `queue/iosched` phụ thuộc bộ lập lịch đang chạy. Các mốc mq-deadline dùng bội số của 4 ms theo `CONFIG_HZ=250`. Tên thiết bị được kiểm tra khi chạy. eMMC chỉ hiện nếu thực sự có thiết bị tương ứng.
- **Màn hình và pin.** Chu kỳ đo FPS chỉ thay đổi khoảng lấy mẫu. Tần số quét, sạc ban đêm và tạm ngưng sạc đã có trong Toolkit. Công tắc `charge_control_en` phụ thuộc hỗ trợ của firmware. Danh mục không ghi dòng điện, điện áp, giới hạn nhiệt hoặc giá trị cảm biến giả.
- **Quyền truy cập.** Các tệp lệnh, tệp chỉ ghi, bộ đếm tự thay đổi, cấu hình nhiều trường ngoài 23 quy tắc bên dưới, đường dẫn theo PID, nút gỡ lỗi và tùy chọn bảo mật không thuộc danh mục. Quyền ghi do kernel báo chưa đủ để xác nhận một driver có thể nhận giá trị mới.

## Đối chiếu các điều khiển theo nhà sản xuất

- **Qualcomm DCVS.** Hai nút Waipio được khai báo tại [waipio.dtsi](../../../arch/arm64/boot/dts/vendor/qcom/waipio.dtsi#L2956). Tên thiết bị gồm địa chỉ và tên nút theo [of_device_make_bus_id](../../../drivers/of/device.c#L336). Driver [DCVS](../../../drivers/soc/qcom/dcvs/dcvs.c#L711) tạo nhóm dưới CPU và [BWMON](../../../drivers/soc/qcom/dcvs/bwmon.c#L2219) tạo thư mục theo tên thiết bị. Có 16 tham số cho DDR và 16 cho LLCC. Không đặt xung hay điện áp trực tiếp. Khoảng lấy mẫu phải nhỏ hơn hoặc bằng cửa sổ đo. Nếu cần hoàn tác cả hai, hãy khôi phục khoảng lấy mẫu trước khi thu nhỏ cửa sổ.
- **Xiaomi.** Các nút `power_save` và `balance_mode` lưu giá trị gợi ý cho phần mềm quản lý điện năng. Driver không định nghĩa hiệu ứng riêng cho từng ROM. Giá trị ban đầu của hai mục `power_save` là `-1`. Không điều chỉnh giới hạn sáng theo nhiệt độ, giả lập nhiệt độ hay ép HBM.
- **Oplus.** Các giới hạn chờ khóa mutex và rwsem dùng nano giây. Tham số Binder nằm trong module `binder_sched`. Nút `sched_assist_enabled` trả về chuỗi có tiền tố `enabled=`. Trình đọc xử lý riêng định dạng của nút này trước khi đối chiếu. Tại [early_detect.c](../../../drivers/soc/oplus/game_opt/early_detect.c#L315), ghi 0 vào FPS mục tiêu không khôi phục độ dài khung hình, nên app chỉ cho đổi khi giá trị hiện hành là một mức FPS hợp lệ.
- **Rung và cảm ứng.** Không ghi vào [primitive_duration](../../../drivers/input/misc/qcom-hv-haptics.c#L6096) vì driver nhận mã hiệu ứng nhưng trả về thời lượng. Các nút chạy hiệu ứng, hiệu chuẩn, tăng điện áp, giá trị gain thô và mặt nạ cử chỉ nhiều trường đều bị loại. Giữ hai điều khiển Xiaomi có giá trị 0 hoặc 1.
- **Thiết bị nhập.** Chu kỳ thăm dò của USB HID chỉ có hiệu lực khi khởi tạo thiết bị. Giá trị 0 dùng mặc định của thiết bị. Khi thay đổi, có thể cần cắm lại chuột, bàn phím hoặc tay cầm.
- **Bộ nhớ.** `kcompressd` có độ dài hàng đợi từ 0 đến 256, trong đó 0 tắt việc chuyển nén swap sang luồng nền. Các ngưỡng bảo vệ trang giới hạn từ 0 đến 20% trong ứng dụng vì ngưỡng quá cao dễ làm hệ thống thiếu bộ nhớ.

## Đọc kết quả

Quy tắc chỉ giới hạn những giá trị được gửi. Driver có thể từ chối hoặc làm tròn giá trị. Trong trường hợp đó app báo lỗi đối chiếu, không tự thử lại. Các giá trị ngoài khoảng hỗ trợ, chẳng hạn FPS bằng 0, chỉ được hiển thị. Đọc được một mục không chứng minh rằng có thể ghi vào mục đó.

- `power/control` chọn quản lý điện năng tự động hoặc giữ thiết bị hoạt động. Tùy chọn này có thể làm tăng điện năng tiêu thụ.
- `power/async` thay đổi cách driver tham gia quá trình ngủ của hệ thống. Nếu không chắc về thiết bị cụ thể, giữ mặc định.
- Các giới hạn SLUB chỉ áp dụng cho cache đã chọn. Không có thao tác ghi hàng loạt. Giá trị `cpu_partial` khác 0 có thể bị từ chối khi cache không hỗ trợ.
- Các thư mục theo thiết bị xuất hiện tùy phần cứng. Các tên dạng `loop#`, `ram#` và `policy#` chỉ khớp chỉ số dạng số.

## Phân biệt tham số và thao tác của driver

Các lựa chọn Game First chỉ thay đổi cờ ưu tiên nhận và gửi của driver Oplus.
Chúng còn phụ thuộc dịch vụ của ROM, trạng thái trò chơi và UID mà dịch vụ
đang quản lý. Cửa sổ đo tải khung hình chỉ xuất hiện khi driver tạo nó.
Việc chọn cửa sổ đo không thay đổi FPS của game.

Một số tệp có quyền ghi nhưng không có giá trị có thể đặt lại. Ví dụ,
`dsu_freq` chỉ có hàm đọc và `epoll_notify` dùng cho sự kiện. Tên
`fastdiscard_enable` và `fastdiscard_en` trỏ tới cùng một trình điều khiển.
Ứng dụng dùng tên thứ hai. Thiết lập Binder trong `fg_list_enable` của
procfs điều khiển cờ động riêng với cờ tĩnh trong sysfs.

Trong danh sách QEMU và đường dẫn thực, **Có bit ghi** lọc theo bit
quyền của tệp. **Có trình chỉnh** lọc các đường dẫn vừa có bit đọc và ghi vừa
khớp quy tắc hoặc màn hình điều chỉnh riêng của ứng dụng. Dữ liệu QEMU
luôn chỉ đọc, ngay cả khi mở từ máy đã cấp root.


## Các điều khiển có nhiều trường và giới hạn theo thiết bị

- **TCP.** `tcp_rmem` và `tcp_wmem` dùng ba số byte cách nhau bằng dấu cách. Ba mức tối thiểu, mặc định, tối đa phải tăng dần hoặc bằng nhau. Giới hạn riêng của từng trường nằm trong cột thứ năm, ngăn cách bằng dấu phẩy.
- **UKSM.** `eval_intervals` và `cpu_ratios` dùng bốn trường theo bốn cấp quét. Mỗi khoảng đánh giá từ 50 đến 60.000 ms. Mỗi tỷ lệ từ 1 đến 1.000 tính bằng 0,01% CPU hoặc `MAX/n` với n thuộc 1, 2, 4, 5, 10. Những số chia này cho phép đọc lại đúng sau khi [driver UKSM](../../../mm/uksm.c#L5319) quy đổi. Thời gian nghỉ có thể thay đổi trong lúc UKSM tự điều chỉnh.
- **ARP và NDP.** Ghi một tham số cho một giao diện có thể ngắt kế thừa từ `default` đến khi giao diện được tạo lại, kể cả khi khôi phục số cũ. Thay đổi `default` có thể áp dụng cho nhiều giao diện. Xem [neigh_proc_update](../../../net/core/neighbour.c#L3572).
- **Bộ nhớ đệm ghi.** Với BDI, 10.000 ppm tương đương 1%. Kernel kiểm tra tổng tỷ lệ tối thiểu của các thiết bị. Độ sâu hàng đợi chỉ được chỉnh khi bộ lập lịch I/O là `none` để tránh đặt lại tham số của bộ lập lịch khác.
- **Tự ngủ.** [Driver nguồn](../../../drivers/base/power/sysfs.c#L182) có thể trả lỗi dù tệp tồn tại. Giá trị −1 ngăn thiết bị tự ngủ. Trong ảnh QEMU, chỉ 1 trong 209 đường dẫn cho đọc.
- **UCLAMP.** Hai giới hạn toàn hệ thống nằm trong khoảng 0 đến 1024. Khi giảm cả hai, hạ giới hạn min trước. Khi tăng cả hai, tăng max trước. Khôi phục giá trị cũ không tắt cơ chế theo dõi UCLAMP đã kích hoạt. Xem [sched/core.c](../../../kernel/sched/core.c#L1900).
- **CPU idle.** Chỉ bộ điều phối có trong `available_governors` mới được chọn. Độ trễ đánh thức 0 bỏ giới hạn của CPU tương ứng. Giá trị `n/a` không thể chỉnh bằng quy tắc số.
- **WALT.** Các cặp ngưỡng di chuyển ứng với hai ranh giới giữa ba cụm CPU. Ngưỡng lên thông thường phải lớn hơn hoặc bằng ngưỡng xuống. Với ngưỡng sớm, ngưỡng lên phải nhỏ hơn ngưỡng xuống. Các dãy tải gồm tám số cho CPU 0 đến 7. Khoảng xét lại chuỗi xử lý gồm số mili giây và số cửa sổ bỏ qua. Xem [sysctl.c](../../../kernel/sched/walt/sysctl.c#L638).
- **Gom tác vụ và giữ tải.** Trên mayfly, hai dãy ngưỡng gom tác vụ có ba trường theo thứ tự cụm, lần lượt giới hạn ở 0–100% và 0–1024 đơn vị tải. Thời gian giữ bận của từng CPU gồm tám trường, mỗi trường từ 0 đến 1.000.000.000 ns. Có thể đặt các trường độc lập. Phải nhập đủ số trường.
- **Đồng bộ tải.** Hai chiều giữa cụm 1 và 2 dùng cấu hình riêng. Trường đầu nhận 0–1024, hai trường sau nhận 0–100. Các giá trị này chỉ có tác dụng khi đồng bộ tải hoạt động và cửa sổ WALT ngắn hơn 16 ms. Từ 16 ms trở lên, kernel dùng bảng 60 FPS riêng.
- **Tăng tốc pipeline.** Ba trường `sched_lrpb_active_ms` ứng với cửa sổ ≤8 ms, 12 ms và ≥16 ms. Giới hạn trên tương ứng là 8, 12 và 16 ms. Đặt 0 để tắt tăng tốc cho riêng nhóm đó.
- **Ngưỡng core_ctl.** Cụm bắt đầu tại CPU 0, 4 và 7 có lần lượt 4, 3 và 1 mức theo số nhân hoạt động. Trước khi ghi, app kiểm tra từng cặp `0 ≤ busy_down_thres ≤ busy_up_thres ≤ 100` theo phần trăm. Xem [core_ctl.c](../../../kernel/sched/walt/core_ctl.c#L609).
- **Mic và cảm ứng.** Độ trễ mở tiếng LPASS TX từ 40 đến 200 ms và VA từ 40 đến 100 ms. Độ trễ cao có thể làm mất đầu câu. Driver có thể tăng độ trễ cho mic analog. FTS cho phép bật hoặc tắt chống chạm nhầm và đặt vùng mép rộng 1–60 px. Giữ màn hình sáng và kiểm tra lại cảm ứng vì giá trị đọc lại đến từ bộ nhớ đệm của driver.
- **Mạng.** Bộ hẹn giờ IGMP, MLD và tìm bộ định tuyến IPv6 chỉ dùng thư mục giao diện hoặc `default`. Với IPv4, ghi riêng có thể ngắt kế thừa. Với IPv6, mặc định được sao chép khi khởi tạo giao diện. Không thay đổi `conf/all` cho sáu tham số này.

## Lệnh SLUB cho từng cache

Hai thao tác này độc lập với 625 mẫu giá trị. Chọn **/sys → Lệnh SLUB** và
chạm một cache. Ứng dụng kiểm tra đường dẫn và điều kiện hỗ trợ trước khi
hiện xác nhận, rồi kiểm tra lại trước khi thực thi. Mỗi lần chỉ chạy một
lệnh trên cache đã chọn. Không tự chạy khi khởi động và không thể hoàn tác.

- [shrink](../../../mm/slub.c#L5931) yêu cầu thu hồi slab trống. Kernel có
  thể nhận lệnh ngay cả khi không giải phóng được bộ nhớ.
- [validate](../../../mm/slub.c#L5888) chỉ hoạt động khi cache đã bật gỡ lỗi
  SLUB. App không tự bật cờ gỡ lỗi. Kết quả thành công cho biết kernel đã
  nhận lệnh, không chứng minh cache hoàn toàn không có lỗi.

Cả hai thao tác có thể gây khựng trong lúc xử lý. Ảnh chụp ngoại tuyến chỉ
cho biết tệp nào đã xuất hiện trên QEMU và không cho chạy lệnh.

## Ổ lưu trữ và bí danh sysfs

Mẫu `/sys/block/@/queue/` chỉ nhận tên ổ gồm `sd` và một hay nhiều
chữ cái thường, chẳng hạn `sda`, `sdb` hoặc `sdaa`. Không nhận tên phân
vùng. Mỗi lần chỉnh chỉ ghi một ổ. Chuyển bộ lập lịch có thể đặt lại
tham số của ổ đó. Chọn quét lại sau khi đổi bộ lập lịch. Mục Hệ thống
vẫn có thiết lập chung riêng biệt cho tất cả ổ `sd*`.

Trình quét kiểm tra đích của các bí danh đã đăng ký trong `/sys/block`
và `/sys/class`. Trình chỉnh nâng cao so sánh đường dẫn thực trước khi
đọc và ghi, rồi kiểm tra giá trị cũ trước khi ghi. Việc kiểm tra đường dẫn
không nhận diện được thiết bị khác tái sử dụng chính xác cùng đường dẫn.
Quét lại khi cắm hoặc rút thiết bị.

## Adreno trên mayfly

Tám mẫu bổ sung gồm bốn tham số hàng đợi, một cờ yêu cầu mức L3 và ba
mức DCVS của KGSL. Tham khảo [adreno_dispatch.c](../../../vendor/xiaomi/sm8450-modules/qcom/opensource/graphics-kernel/adreno_dispatch.c#L2627)
và [adreno_sysfs.c](../../../vendor/xiaomi/sm8450-modules/qcom/opensource/graphics-kernel/adreno_sysfs.c#L557).
DCVS dùng các mức 0x0 đến 0x3. Đọc lại chỉ xác nhận mức driver đã lưu.
Firmware có thể từ chối. Các module đồ họa ngoài cây không có trong danh
sách module tham chiếu nên cần đối chiếu lại trên ROM. Nút throttling
trong driver này chỉ có tác dụng trên Adreno 540.


## EROFS và Qualcomm Memlat

Mỗi phân vùng EROFS có thể cho chỉnh `sync_decompress`. Mức 0 để kernel
tự chọn, mức 1 áp dụng cả cho lượt đọc nhỏ, mức 2 tắt giải nén đồng bộ.
Chế độ tự động có thể chuyển sang 1 khi kernel cần. Bản cập nhật EROFS
còn cho chỉnh `dir_ra_bytes`, mặc định 16.384 byte. Đặt 0 để tắt đọc trước
thư mục. Hai mục đã qua thử đọc, ghi và khôi phục trong máy khách ARM64
có gắn ảnh EROFS. Trên mayfly chỉ thấy `sync_decompress` khi quét.

Memlat hỗ trợ chu kỳ lấy mẫu 4–32 ms và ngưỡng số lệnh giữa hai lần trượt
bộ nhớ đệm 50–800 cho 11 bộ theo dõi của DDR, DDRQOS, LLCC và L3.
Chu kỳ ngắn có thể tăng tải CPU. Ngưỡng cao có thể tăng nhu cầu băng
thông. Chỉ thay đổi khi đã ghi lại giá trị cũ. Trên nền tảng có CPUCP,
thay đổi chu kỳ chung còn có thể tác động tới firmware.

Lần quét chỉ đọc trên mayfly khớp 427 mẫu ở bản 488. Đối chiếu lại tên
và quyền đã lưu với 625 mẫu cho thấy 521 mẫu có đường dẫn tương ứng.
137 mẫu mới chưa được kiểm tra trực tiếp trên điện thoại. Các mục còn lại tùy bộ lập lịch I/O, governor CPU, driver
và phiên bản kernel. Quyền tệp không thể xác nhận hiệu quả của thay đổi.

## Ngưỡng ghi và ZRAM

Trong **Hệ thống → VM · ZRAM**, hai hàng điều chỉnh ngưỡng để bắt đầu
ghi nền và ngưỡng làm chậm tiến trình ghi. Mỗi hàng có hai đơn vị loại
trừ nhau. App cho nhập 1–100% hoặc 1.048.576–536.870.912 byte. Các mức
MiB chỉ điền giá trị vào ô. App yêu cầu xác nhận rồi đối chiếu cả phần
trăm lẫn số byte, đọc lại sau ghi và chỉ lưu khóa đang dùng. Các mục
này có trình chỉnh riêng, không tính trong 625 mẫu. Nếu lưu thất bại sau
khi áp dụng, chọn **Lưu giá trị hiện tại** để kiểm tra và lưu lại mà
không ghi lại sysctl. Nếu tệp cũ có cả hai đơn vị của cùng một ngưỡng,
app bỏ qua cả hai khi áp dụng. Chọn lại ngưỡng cần lưu để xóa xung đột.
DoraCore Toolkit Boot 2.3 hỗ trợ khôi phục byte. Module gốc được ưu tiên
nếu cùng bật và có thể chưa hỗ trợ các khóa mới. Xem
[page-writeback.c](../../../mm/page-writeback.c#L516).
Nếu đặt ngưỡng nền bằng hoặc cao hơn ngưỡng chính, kernel có thể dùng
một nửa ngưỡng chính để ghi nền. Giới hạn trên giao diện là giới hạn
ứng dụng, không đại diện cho mọi giá trị kernel chấp nhận.

Mục `zram_recomp_immediate` dùng cho tất cả ổ ZRAM có hỗ trợ nén nhiều
thuật toán. Giá trị 0 chỉ thử thuật toán chính. Mức 1–3 cho phép thử
thêm các thuật toán đã cấu hình nếu trang mới vẫn quá lớn. Đây là thay
đổi cho phiên hiện tại. App không nén lại trang cũ hay khởi tạo lại ổ.
Xem [zram_drv.c](../../../drivers/block/zram/zram_drv.c#L1824).

## F2FS theo phân vùng

Chọn **Hệ thống → F2FS** để lọc danh sách theo phân vùng. Khi chưa kết
nối root, app hiển thị 37 mẫu. Khi đã kết nối, app nhận diện cả ổ
device mapper và tên khối thông thường có tệp `features`. Các thư mục
chung `features` và `tuning` không phải phân vùng.

Trước khi ghi, app đối chiếu số thiết bị, thế hệ ổ, tệp sysfs, mã lần
gắn và các tùy chọn liên quan trong `/proc/self/mountinfo`. Nếu không
thể xác nhận đúng ổ thì không ghi. Khi đọc lại mà thông tin đã thay
đổi, app yêu cầu quét lại. Các bước này không tạo giao dịch nguyên tử.

- Chỉ chỉnh các ngưỡng thu hồi theo khối khi dùng `discard_unit=block`
  và bật `discard`. Bộ đệm nén cần `compress_cache`. Ngưỡng nóng, ấm
  và trọng số tuổi cũ cần `age_extent_cache` và sáu nhật ký.
- Khi đã gắn với `atgc`, có thể đặt tỷ lệ, số ứng viên và trọng số.
  Các giá trị này chờ ATGC hoạt động. Chỉ chỉnh ngưỡng tuổi khi
  `atgc_enabled` bằng 1 để tránh kích hoạt ATGC từ màn hình này.
- Tắt thống kê I/O làm mất bộ đếm. Đặt lại giá trị không phục hồi dữ
  liệu thống kê. Chu kỳ checkpoint không bảo đảm thời điểm ghi xuống ổ.

Xem [quy tắc ghi của F2FS](../../../fs/f2fs/sysfs.c#L585) và
[bài thử trên bản sao phân vùng tạm](tests/README.md).

## EXT4 và hàng đợi công việc

Mười tám điều khiển EXT4 áp dụng riêng cho từng phân vùng. Ngoài đọc
trước inode và thống kê, app có thể chỉnh giới hạn quét tuyến tính, số
cụm cấp phát trước, ngưỡng ghi số không và các tham số đọc trước bitmap.
Giới hạn đọc trước bitmap có thể bị vượt trong các lượt tìm kiếm tốn kém.
Việc khôi phục tham số không hoàn tác các khối đã cấp phát.
Với hệ thống tệp gắn chỉ đọc, các tham số cấp phát có thể không ảnh hưởng
đến tải thực tế. Xem [ext4/sysfs.c](../../../fs/ext4/sysfs.c#L209).

Sáu mục giới hạn nhật ký kiểm soát số lỗi, cảnh báo và thông báo mỗi
chu kỳ. Tên tệp có đuôi `_interval_ms` nhưng [EXT4](../../../fs/ext4/sysfs.c#L222)
dùng trực tiếp số jiffies của [bộ giới hạn](../../../lib/ratelimit.c#L33).
Với HZ=250, 1.250 jiffies tương ứng 5 giây. App chấp nhận 250–2.500
jiffies và 5–20 thông báo. Giới hạn thấp có thể làm mất thông tin chẩn
đoán. Giá trị cao có thể tạo quá nhiều nhật ký.

Bốn điều khiển workqueue ban đầu áp dụng cho từng hàng đợi có tệp `per_cpu`.
`max_active` giới hạn công việc chạy đồng thời. Nếu giá trị hiện tại là 1,
app chỉ cho xem để tránh thay đổi thứ tự xử lý. Các mục `nice`,
`affinity_scope` và `affinity_strict` phụ thuộc vào loại hàng đợi.
`default` kế thừa phạm vi ưu tiên CPU chung của hệ thống. Ví dụ, kernel
có thể báo `default (cache)`. Xem [workqueue.c](../../../kernel/workqueue.c#L6234).

Đã thử thay đổi rồi khôi phục từng mục trên QEMU bằng BusyBox và mksh.
Trong dữ liệu mayfly đã lưu, 54 phân vùng EXT4 và 52 hàng đợi đóng góp
1.180 đường dẫn khớp 22 mẫu này.

Mức đọc trước thiết bị chấp nhận cả 4.096 và 8.192 KiB để có thể khôi phục
giá trị khởi tạo theo [disk_update_readahead](../../../block/blk-settings.c#L462).
Dùng Tinh chỉnh để chọn một ổ. Trang Hệ thống áp dụng đồng thời cho các ổ
SCSI. Tùy chọn 8.192 KiB chưa bao quát thiết bị có kích thước I/O tối ưu lớn hơn.

## CPU và giới hạn hàng đợi truyền

- **WALT.** `task_thres` là số tác vụ chờ chạy để yêu cầu mọi nhân trong cụm.
  Ngưỡng không được thấp hơn số nhân trong cụm. Mức 4294967295 tắt ngưỡng.
- **Nghỉ CPU.** `state1/disable` chỉ thay đổi trạng thái nghỉ 1 của từng CPU.
  `sleep_disabled` giới hạn độ sâu nghỉ cho các CPU hoạt động khi dùng
  qcom-cpu-lpm. Hai công tắc có thể làm tăng mức tiêu thụ pin. Trạng thái
  nghỉ số 0 vẫn được giữ nguyên.
- **BQL.** Mục `hold_time` dùng mili giây. Giá trị mặc định 1000 tương ứng
  một giây. Hai giới hạn tính bằng byte và phải thỏa `limit_min ≤ limit_max`.
  App kiểm tra giới hạn còn lại của cùng hàng đợi trước khi ghi. Hoàn tác
  giá trị không phục hồi lịch sử điều chỉnh của driver. Các mục chỉ có tác
  dụng nếu driver cập nhật lượng dữ liệu truyền cho BQL. Xem
  [net-sysfs.c](../../../net/core/net-sysfs.c#L1346).


## Phân tải mạng và phân giải địa chỉ

Trong Tinh chỉnh, tìm `rps_cpus`, `xps_cpus` hoặc `xps_rxqs` và chọn đúng
giao diện cùng hàng đợi. Quy tắc `mask32` dùng mặt nạ hệ 16 tối đa 32 bit.
Chạm từng CPU hoặc hàng đợi RX để bật hay tắt. Bỏ chọn tất cả để xóa ánh
xạ. App loại CPU cô lập khỏi lựa chọn RPS, kiểm tra lại các bit trước
khi ghi và đọc lại sau khi ghi. Khi chỉnh từng giao diện, app kiểm tra
lại `ifindex` từ lần đọc trước. Nếu giao diện cùng tên đã đổi chỉ số,
hãy quét lại. Các lần kiểm tra không khóa giao diện trong kernel.

- **RPS** chọn CPU xử lý gói từ một hàng đợi nhận. Giá trị mặc định
  `rps_default_mask` áp dụng cho hàng đợi tạo sau này.
- **XPS** chọn CPU hoặc hàng đợi nhận ghép với hàng đợi truyền.
  App yêu cầu có nhiều hàng đợi truyền. Driver có thể tự chọn hàng đợi.
  Xem [net-sysfs.c](../../../net/core/net-sysfs.c#L1493).
- **RFS** sử dụng cả bảng luồng chung và bảng của từng hàng đợi nhận.
  App cho phép 0 để tắt hoặc lũy thừa của 2 đến 65.536 mục. Thay đổi
  kích thước làm mất các ánh xạ đã học. Khôi phục số mục không phục hồi
  các ánh xạ này.
- **ARP và NDP** có ngưỡng hàng đợi proxy, độ trễ phản hồi proxy và số
  lần truy vấn dịch vụ phân giải. Tăng `app_solicit` khi không có dịch vụ
  lắng nghe có thể làm chậm kết nối. IPv4 có thêm thời gian giữ ánh xạ
  `locktime`. Đơn vị cs bằng 10 ms. App chỉ cung cấp các mức đổi được
  chính xác ở HZ=250. Xem [neighbour.c](../../../net/core/neighbour.c#L3749).

## Lịch I/O theo ổ

Chọn `scheduler` của ổ loop, SCSI hoặc eMMC. App chỉ hiển thị các bộ lập
lịch vừa đọc được trên ổ và có trong danh mục. Sau khi đổi, app quét lại
để cập nhật các mục trong `iosched`. Việc đổi có thể làm mất tinh chỉnh
của bộ lập lịch trước. App so sánh đường dẫn và `diskseq` trước khi ghi
để phát hiện ổ đã bị thay thế. Thao tác này không khóa ổ trong kernel.

- **Độ sâu hàng đợi** chỉ chỉnh trên loop và eMMC khi dùng `none`.
  Với SCSI, các ổ có thể dùng chung tài nguyên của bộ điều khiển nên
  app chỉ hiển thị thông tin. Driver còn kiểm tra số
  thẻ dự trữ và giới hạn của thiết bị. [Hàm đổi độ sâu](../../../block/blk-mq.c#L4864)
  có thể tạm dừng I/O.
- **BFQ** yêu cầu đặt `slice_idle_us` từ 8.000 µs trước khi bật
  `strict_guarantees` để [driver](../../../block/bfq-iosched.c#L7585)
  không tự tăng thời gian chờ. Tắt tùy chọn không đặt lại thời gian chờ.
- **ADIOS** có thời hạn riêng cho đọc, ghi và discard theo nano giây.
  Đổi một thời hạn [đặt lại mô hình độ trễ](../../../block/adios.c#L1678)
  của thao tác tương ứng. Ghi lại con số cũ không khôi phục dữ liệu đã học.
- **Kiểm tra phương tiện lưu trữ** dùng `events_dfl_poll_msecs` cho các ổ
  dùng chu kỳ mặc định và hỗ trợ kiểm tra định kỳ. 0 tắt bộ hẹn giờ chung.
  Tệp `events_poll_msecs` của một ổ vẫn có thể xuất hiện dù ghi bị từ chối.
- **Giới hạn BDI** có thể biểu diễn dưới dạng phần trăm nguyên, số byte
  hoặc ppm. Các mục `min_ratio` và `min_bytes` mở `min_ratio_fine` của
  cùng thiết bị. Hai mục tối đa cũng dùng `max_ratio_fine`. Chỉ tạo liên
  kết khi có mục chính xác với cả bit đọc lẫn ghi. App chỉ ghi theo ppm.
  Với thiết bị khối, app kiểm tra liên kết BDI và đối chiếu `diskseq`
  của ổ gốc để từ chối ghi khi ổ đã thay đổi.
  Giá trị byte phụ thuộc [ngưỡng ghi hiện tại](../../../mm/page-writeback.c#L695).

## Nguồn đánh thức và CPU của workqueue

- **Đánh thức thiết bị** dùng `power/wakeup`. App kiểm tra tệp `uevent`
  và `power/wakeup_count` cùng thiết bị. Bộ đếm chỉ tăng trong giai đoạn kiểm tra sự kiện trước khi ngủ.
  Số 0 không có nghĩa là thiết bị chưa phát sự kiện. Tắt có thể làm chậm thông báo hoặc khiến thiết bị
  không đánh thức được máy. App chặn tắt ở các đường dẫn nhận diện là
  phím nguồn, phím GPIO, RTC hoặc báo thức. Tên driver khác có thể
  không khớp. Xem [mã quản lý nguồn](../../../drivers/base/power/sysfs.c#L324).
- **Âm thanh** dùng `pmdown_time` cho từng liên kết phát ASoC có
  `dapm_widget` và `uevent`. App cho phép 0–5.000 ms. Giá trị 0 yêu cầu
  tắt ngay khi dừng phát. Độ trễ ngắn có thể gây tiếng bật giữa hai bài.
  [Driver](../../../sound/soc/soc-pcm.c#L310) có thể bỏ qua thiết lập.
- **CPU của workqueue** dùng mặt nạ yêu cầu và hiển thị phần giao với
  giới hạn chung. App chỉ chấp nhận lựa chọn có ít nhất một CPU đang
  hoạt động trong giới hạn đó. Bộ xử lý có thể tiếp tục công việc cũ
  trên CPU trước khi đổi. App khóa mục này khi hàng đợi gắn từng CPU
  hoặc giới hạn đồng thời là 1. Xem [workqueue.c](../../../kernel/workqueue.c#L3932).
- **Nhật ký ngủ và thức** gồm `pm_print_times` và `pm_debug_messages`.
  Bật có thể làm tăng số bản ghi và thời gian xử lý. Kernel bỏ qua
  lệnh ghi vào [pm_freeze_timeout](../../../kernel/power/main.c#L976)
  và [rq_based_seq_io_merge_deadline](../../../drivers/md/dm-rq.c#L427).

## Kiểm tra tự ngủ và liên kết mạng

Trong **/sys → Tự ngủ**, chọn **Kiểm tra** để đọc thử các tệp
`power/autosuspend_delay_ms` dưới thiết bị có `uevent`. Bộ lọc từ khóa
chỉ thay đổi danh sách hiển thị. Phép kiểm tra vẫn chạy cho mọi thiết bị.
Khi driver chưa bật tự ngủ, [hàm đọc](../../../drivers/base/power/sysfs.c#L182)
trả lỗi. Quyền ghi và chế độ `auto` không xác nhận khả năng này.
Mở lại một mục sẽ đọc giá trị và kiểm tra thiết bị hiện tại.
Giá trị −1 ngăn thiết bị tự ngủ. Giá trị 0 cho phép tự ngủ không chờ.

Trong **/proc/sys**, `base_reachable_time` và `retrans_time` mở trình
chỉnh tương ứng theo mili giây. `unres_qlen` mở `unres_qlen_bytes`.
Các liên kết này cần mục đích có quyền đọc và ghi trong cùng lần quét,
đúng giao diện và phiên bản IP. App giữ đường dẫn gốc trong JSON và chỉ
đọc hoặc ghi mục đích. Xem [neighbour.c](../../../net/core/neighbour.c#L3751).

## Khám phá mạng và nhóm multicast

Trong **Tinh chỉnh**, tìm tên giao diện hoặc tham số. Mỗi mục dưới
`conf` áp dụng cho một giao diện cụ thể hoặc `default`. Với IPv4,
giá trị mặc định có thể ảnh hưởng nhiều giao diện còn kế thừa. IPv6
sao chép mặc định cho giao diện mới. Thay đổi này không ghi vào `conf/all`.

- **ARP và NDP** có thể thông báo khi kết nối hoạt động trở lại hoặc
  địa chỉ phần cứng thay đổi. Thông báo được bật nếu một trong hai
  thiết lập chung và riêng bật. Xóa bộ nhớ đệm khi mất kết nối cần cả
  hai cùng bật. Giữ thông tin cũ có thể gây lỗi khi chuyển mạng.
- **IGMP và MLD** hỗ trợ lựa chọn phiên bản. IGMP ưu tiên v1, rồi v2,
  tùy thuộc cả truy vấn gần đây. Giá trị 3 tương đương tự động. MLD
  ưu tiên phiên bản bắt buộc tại `conf/all`. Ép MLDv2 bỏ qua truy vấn v1.
  Xem [igmp.c](../../../net/ipv4/igmp.c#L122) và [mcast.c](../../../net/ipv6/mcast.c#L1269).
- **IPv6** cho phép đặt 1–3 lần kiểm tra trùng địa chỉ, thời gian thăm
  dò 60–300 giây và độ trễ tìm bộ định tuyến 0–3 giây. Số lần yêu cầu
  có thể đặt −1 để tiếp tục thử hoặc chọn 3–6 lần. Mức 0 tắt cơ chế
  tìm kiếm nên không nằm trong danh mục. Tùy chọn `force_tllao` yêu cầu
  gửi kèm địa chỉ phần cứng khi liên kết hỗ trợ.
- **Giới hạn multicast** từ 1 đến 256 cho số nhóm mỗi socket và số
  nguồn mỗi bộ lọc. QRV từ 1 đến 7. Đây là giới hạn của app. QRV
  lớn hơn có thể tăng lưu lượng và bộ định tuyến có thể thay đổi hệ
  số theo giao diện. Hai tham số MLD bên ngoài `conf` dùng chung toàn hệ
  thống.

Với sáu mục chịu ảnh hưởng của `conf/all`, bản xem trước hiển thị giá
trị chung và lựa chọn mới. Nếu giá trị chung hoặc chỉ số giao diện thay
đổi trước khi ghi, app yêu cầu quét lại. Các bước kiểm tra không khóa
thiết bị và không ngăn dịch vụ ROM ghi đè sau đó.

## Trò chơi và tăng tốc khi chạm

- **Tự ghim luồng.** `skip_gameself_setaffinity` chỉ nhận 0 hoặc 1 trong
  app. Bật sẽ bỏ qua yêu cầu tự chọn CPU từ tiến trình trò chơi mà
  [Game Opt](../../../drivers/soc/oplus/game_opt/debug.c#L109) đang quản lý.
  Kernel đã xử lý riêng một số trò chơi Unity. Nếu cờ gỡ lỗi khác đang
  bật, app chỉ hiển thị giá trị.
- **Theo dõi khung hình.** Ghi `flt_enable` lần đầu sẽ đăng ký các hàm
  theo dõi cho đến khi khởi động lại. Mỗi lần ghi đều xóa bộ đếm và danh
  sách tác vụ. Khi bật hoặc tắt, app quét lại vì [driver](../../../drivers/soc/oplus/game_opt/frame_load.c#L561)
  có thể vừa tạo `std_window_size`. Hệ thống phải nhận diện trò chơi
  và các luồng dựng hình để có dữ liệu.
- **Tăng tốc khi chạm.** WALT nhận đủ tám số kHz theo CPU 0 đến 7.
  Chọn một mức sẽ thay đổi các CPU cùng chính sách và giữ nguyên những
  CPU khác. App chỉ cho ghi 0 hoặc mức có trong bảng xung của thiết bị.
  Nếu bảng bị thiếu hoặc giá trị cũ ngoài danh sách, app không ghi.
  [WALT](../../../kernel/sched/walt/input-boost.c#L61) dùng CPU đại diện
  của từng chính sách. Tám số 0 tắt cơ chế tăng tốc khi chạm.
- **Ngưỡng gom tác vụ.** Hai hàm đọc toàn cục
  [sched_idle_enough](../../../kernel/sched/walt/sysctl.c#L842) và
  [sched_cluster_util_thres_pct](../../../kernel/sched/walt/sysctl.c#L903)
  có thể ghi đè cấu hình riêng của cụm. App dùng các tệp có đuôi `_clust`.
