import numpy as np
import matplotlib.pyplot as plt

def autolabel(rects):
	for rect in rects:
		width = rect.get_width()
		plt.text(width + 1.0, rect.get_y(), '%s' % int(width))

divisions = ["copy_clear","erase_50_reinsert","erase_all","erase_by_iterator","find_hit_100","find_miss","find_mixed","insert_backtrace","insert_erase","insert_find_erase","insert_hit","insert_l3_cache","insert_no_reserve","insert_reserve","iter_all","multi_small_ife","update_value"]

plt.figure(figsize=(14,17))
index = np.arange(17)
width = 0.061538

absl_flat= [64,65,43,38,40,37,42,67,99,77,80,78,80,89,64,78,40]
boost_flat= [19,28,21,10,41,24,37,41,54,27,40,68,70,47,35,59,23]
emhash5= [4,46,43,44,34,89,76,75,66,59,65,78,82,48,85,80,38]
emhash6= [4,43,75,93,41,81,61,85,57,67,61,65,69,45,21,74,35]
emhash7= [3,43,67,87,44,88,68,57,52,60,73,84,83,65,20,70,41]
emhash8= [4,58,68,59,54,81,66,82,72,59,65,73,76,41,8,81,39]
emhash9= [99,96,78,83,68,50,45,99,69,98,81,60,53,71,10,79,99]
emilib1= [3,51,26,10,72,29,80,65,65,48,71,92,91,61,35,80,43]
emilib2= [3,58,29,6,52,42,57,59,58,52,72,87,86,64,27,73,37]
emilib3= [5,51,25,10,67,34,72,67,63,44,60,87,89,60,30,90,43]
emilib4= [3,68,29,10,64,49,65,36,34,48,51,67,67,88,35,64,31]
martin_dense= [14,58,93,75,49,41,42,51,63,39,26,49,44,45,12,68,21]
sflat_hash= [44,43,77,69,60,70,76,49,66,66,43,73,77,48,94,76,28]

a1 = plt.barh(index + width * 0,absl_flat,width, label = "absl_flat")
autolabel(a1)

a2 = plt.barh(index + width * 1,boost_flat,width, label = "boost_flat")
autolabel(a2)

a3 = plt.barh(index + width * 2,emhash5,width, label = "emhash5")
autolabel(a3)

a4 = plt.barh(index + width * 3,emhash6,width, label = "emhash6")
autolabel(a4)

a5 = plt.barh(index + width * 4,emhash7,width, label = "emhash7")
autolabel(a5)

a6 = plt.barh(index + width * 5,emhash8,width, label = "emhash8")
autolabel(a6)

a7 = plt.barh(index + width * 6,emhash9,width, label = "emhash9")
autolabel(a7)

a8 = plt.barh(index + width * 7,emilib1,width, label = "emilib1")
autolabel(a8)

a9 = plt.barh(index + width * 8,emilib2,width, label = "emilib2")
autolabel(a9)

a10 = plt.barh(index + width * 9,emilib3,width, label = "emilib3")
autolabel(a10)

a11 = plt.barh(index + width * 10,emilib4,width, label = "emilib4")
autolabel(a11)

a12 = plt.barh(index + width * 11,martin_dense,width, label = "martin_dense")
autolabel(a12)

a13 = plt.barh(index + width * 12,sflat_hash,width, label = "sflat_hash")
autolabel(a13)


file = "int64_t_int.png"

plt.title("int64_t_int-100")
plt.xlabel("performance")
plt.xlabel("gcc 16.2.0 __cplusplus = 201703 x86-64 OS = Win, cpu = AMD Ryzen 7 5800H with Radeon Graphics ")
plt.yticks(index + width / 2, divisions)
plt.legend()
plt.show()
plt.savefig(file)


# gcc 16.2.0 __cplusplus = 201703 x86-64 OS = Win, cpu = AMD Ryzen 7 5800H with Radeon Graphics 