import math

def mean(values):
    sum = 0
    for v in values:
        sum += v
    return sum/len(values)

def stdev(values):
    m = mean(values)
    sum = 0
    for v in values:
        sum += (v-m)*(v-m)
    return math.sqrt(sum/(len(values)-1))

#data_files = [
#    "test0.txt",
#    "test1.txt",
#    "test2.txt",
#    "test3.txt",
#    "test4.txt",
#    "test5.txt",
#]

data_files = [
    "new0.txt",
    "new1.txt",
    "new2.txt",
    "new3.txt",
]

files_lines = []

for f in data_files:
    file = open(f, "r")
    files_lines.append(file.readlines())

print("-------------------------------------------------------------------")
print("print the average failure due to gesture (i.e. not because of time)")
gesture_failure_count = 0
for i, lines in enumerate(files_lines):
    print(i)
    for line in lines:
        if "no" in line:
            if "UP" in line and "DOWN" in line:
                gesture_failure_count += 1
                print("    ", line, end='')
print(gesture_failure_count/(50*len(data_files)))
print("-------------------------------------------------------------------")
print("the average score across participants")
score_sum = 0
scores = []
for i, lines in enumerate(files_lines):
    print(i, end=' -> ')
    for line in lines:
        if "SCORE" in line:
            score = line.split()[1]
            score = score.split("%")[0]
            print(score)
            scores.append(float(score))
print("average score", mean(scores), "standard deviation", stdev(scores))
print("-------------------------------------------------------------------")
print("print out all mismatches")
left_count = 0
middle_count = 0
right_count = 0
for i, lines in enumerate(files_lines):
    for line in lines:
        if "no" in line:
            #print("    ", line, end='')
            if "RIGHT" in line:
                right_count += 1
            if "MIDDLE" in line:
                middle_count += 1
            if "LEFT" in line:
                left_count += 1
left_avg   = left_count/(50*len(data_files))
middle_avg = middle_count/(50*len(data_files))
right_avg  = right_count/(50*len(data_files))
print(f"mistakes: left = {left_count}, right = {right_count}, and middle = {middle_count}")
print(f"avg mistakes: left = {left_avg}, right = {right_avg}, and middle = {middle_avg}")
print("-------------------------------------------------------------------")
